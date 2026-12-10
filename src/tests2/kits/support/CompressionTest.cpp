// Unit tests for the compression algorithms
//
// Copyright 2026, Dario Casalinuovo. All rights reserved.
//
// The old compression_test was a command line tool: it read a file, wrote a
// compressed copy, read that copy back and wrote the decompressed result,
// taking the format from -f and the stream API from -i. These tests do the
// same round trip in memory for every format and both stream APIs, and check
// that the data comes back unchanged.

#include <CompressionAlgorithm.h>
#include <DataIO.h>
#include <ZlibCompressionAlgorithm.h>
#include <ZstdCompressionAlgorithm.h>

#include <memory>
#include <string.h>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>


enum Format {
	kZlib,
	kGzip,
	kZstd,
};


// The tool's processing loop: read \a from until it is dry and write what it
// gives into \a to. \a written receives the number of bytes written.
static status_t
CopyStream(BDataIO* from, BDataIO* to, size_t& written)
{
	written = 0;
	for (;;) {
		uint8 buffer[64 * 1024];
		ssize_t bytesRead = from->Read(buffer, sizeof(buffer));
		if (bytesRead < 0)
			return (status_t)bytesRead;
		if (bytesRead == 0)
			break;

		status_t error = to->WriteExactly(buffer, bytesRead);
		if (error != B_OK)
			return error;

		written += bytesRead;
	}

	return B_OK;
}


//! The parameters the tool built for -f and -<level>. A level below zero
//! stands for the library's own default, the way the enum does.
static BCompressionParameters*
CreateCompressionParameters(Format format, int32 level)
{
	if (format == kZstd) {
		if (level < 0)
			level = B_ZSTD_COMPRESSION_DEFAULT;

		return new BZstdCompressionParameters(level);
	}

	BZlibCompressionParameters* parameters
		= new BZlibCompressionParameters(level);
	parameters->SetGzipFormat(format == kGzip);
	return parameters;
}


static BDecompressionParameters*
CreateDecompressionParameters(Format format)
{
	if (format == kZstd)
		return new BZstdDecompressionParameters;

	return new BZlibDecompressionParameters;
}


//! The input the tool was given: long enough for the processing loop to run
//! over the algorithms' buffer several times.
static std::string
MakeSource()
{
	std::string source;
	for (int32 i = 0; source.size() < 100000; i++)
		source += std::to_string(i) + " ";

	return source;
}


/*	Compresses \a source and decompresses it again through the same stream
	API, checking that the data comes back unchanged. Warns and gives up when
	the algorithm does not support the format at all, which is how a build
	that leaves the format out reports it.
*/
static void
CheckRoundTrip(Format format, bool inputStream, int32 level,
	const std::string& source)
{
	std::unique_ptr<BCompressionAlgorithm> algorithm;
	if (format == kZstd)
		algorithm.reset(new BZstdCompressionAlgorithm);
	else
		algorithm.reset(new BZlibCompressionAlgorithm);

	std::unique_ptr<BCompressionParameters> compressionParameters(
		CreateCompressionParameters(format, level));
	std::unique_ptr<BDecompressionParameters> decompressionParameters(
		CreateDecompressionParameters(format));

	// Compressed at level 0 the source is stored almost verbatim, so the
	// copy has room for it plus the format's own overhead
	std::vector<uint8> compressedBuffer(source.size() + 64 * 1024);
	std::vector<uint8> resultBuffer(source.size());

	BMemoryIO sourceIO(source.data(), source.size());
	BMemoryIO compressedIO(compressedBuffer.data(), compressedBuffer.size());
	BMemoryIO resultIO(resultBuffer.data(), resultBuffer.size());

	BDataIO* stream = NULL;
	status_t error = inputStream
		? algorithm->CreateCompressingInputStream(&sourceIO,
			compressionParameters.get(), stream)
		: algorithm->CreateCompressingOutputStream(&compressedIO,
			compressionParameters.get(), stream);

	if (error == B_NOT_SUPPORTED) {
		WARN("this build cannot compress that format");
		return;
	}
	REQUIRE(error == B_OK);

	size_t written = 0;
	if (inputStream) {
		// Read the compressed data out of the stream
		error = CopyStream(stream, &compressedIO, written);
	} else {
		// Feed the source in, then finish the stream, as the tool did after
		// its processing loop
		error = CopyStream(&sourceIO, stream, written);
		if (error == B_OK)
			error = stream->Flush();
	}
	delete stream;
	REQUIRE(error == B_OK);
	REQUIRE(written > 0);

	BMemoryIO compressedInput(compressedBuffer.data(), written);

	BDataIO* decompressStream = NULL;
	error = inputStream
		? algorithm->CreateDecompressingInputStream(&compressedInput,
			decompressionParameters.get(), decompressStream)
		: algorithm->CreateDecompressingOutputStream(&resultIO,
			decompressionParameters.get(), decompressStream);
	REQUIRE(error == B_OK);

	size_t decompressed = 0;
	if (inputStream) {
		error = CopyStream(decompressStream, &resultIO, decompressed);
	} else {
		error = CopyStream(&compressedInput, decompressStream, decompressed);
		if (error == B_OK)
			error = decompressStream->Flush();
	}
	delete decompressStream;
	REQUIRE(error == B_OK);

	// Back to the original
	REQUIRE(decompressed == source.size());
	CHECK(memcmp(resultBuffer.data(), source.data(), decompressed) == 0);
}


TEST_CASE("compression: round trip", "[compression][support]")
{
	const Format format = GENERATE(kZlib, kGzip, kZstd);
	// The tool's -i option selects the input stream API over the default
	// output stream one
	const bool inputStream = GENERATE(false, true);
	// The tool's -0 ... -9 option, plus the library's own default level
	const int32 level = GENERATE(-1, 0, 1, 9);
	CAPTURE(static_cast<int>(format), inputStream, level);

	CheckRoundTrip(format, inputStream, level, MakeSource());
}
