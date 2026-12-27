// Copyright 2026, Angelo Scarnà. All rights reserved.

// Host test of the clipboard framing in VMwareClipboard.h. From the tree root:
//   g++ -std=c++11 -Wall -Isrc/servers/vmware_clipboard -o vmware_clipboard_test src/tests/host/vmware_clipboard_test.cpp
//   ./vmware_clipboard_test

#include <stdio.h>
#include <string.h>

#include <VMwareClipboard.h>


static int sFailures = 0;

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			printf("FAIL line %d: %s\n", __LINE__, #cond); \
			sFailures++; \
		} \
	} while (0)


// A host holding one selection, handed out once.
struct FakeHost {
	std::string	selection;
	uint32_t	length;
	size_t		offset;
};


static uint32_t
fake_call(uint16_t command, uint32_t argument, void* cookie)
{
	FakeHost& host = *(FakeHost*)cookie;
	switch (command) {
		case VMware::kGetSelectionLength:
			host.offset = 0;
			return host.length;
		case VMware::kGetNextPiece:
		{
			uint32_t piece = 0;
			for (int i = 0; i < 4 && host.offset < host.selection.size(); i++)
				piece |= (uint32_t)(uint8_t)host.selection[host.offset++]
					<< (8 * i);
			return piece;
		}
		case VMware::kSetSelectionLength:
			host.length = argument;
			host.selection.clear();
			return 0;
		case VMware::kSetNextPiece:
			for (int i = 0; i < 4 && host.selection.size() < host.length; i++)
				host.selection += (char)((argument >> (8 * i)) & 0xff);
			return 0;
	}
	return 0;
}


static bool
read_from(const std::string& selection, std::string& text)
{
	FakeHost host = { selection, (uint32_t)selection.size(), 0 };
	return VMware::ReadHostClipboard(fake_call, &host, text);
}


int
main()
{
	std::string text;

	// every tail length of the 4 byte pieces, and UTF-8
	const char* const kSamples[] = { "a", "ab", "abc", "abcd", "abcde",
		"perch\xc3\xa9 \xe2\x82\xac" };
	for (size_t i = 0; i < sizeof(kSamples) / sizeof(kSamples[0]); i++) {
		FakeHost host = { "", 0, 0 };
		CHECK(VMware::WriteHostClipboard(fake_call, &host, kSamples[i]));
		CHECK(host.selection == kSamples[i]);
		CHECK(VMware::ReadHostClipboard(fake_call, &host, text));
		CHECK(text == kSamples[i]);
	}

	CHECK(read_from("one\r\ntwo\rthree\n", text));
	CHECK(text == "one\ntwo\rthree\n");
	CHECK(read_from(std::string("abc\0\0", 5), text));
	CHECK(text == "abc");

	// nothing new, empty, absurd length
	FakeHost host = { "", 0xffffffff, 0 };
	CHECK(!VMware::ReadHostClipboard(fake_call, &host, text));
	host.length = 0;
	CHECK(!VMware::ReadHostClipboard(fake_call, &host, text));
	host.length = VMware::kMaxClipboardLength + 1;
	CHECK(!VMware::ReadHostClipboard(fake_call, &host, text));

	std::string big(VMware::kMaxClipboardLength, 'x');
	CHECK(VMware::WriteHostClipboard(fake_call, &host, big));
	CHECK(host.selection == big);
	CHECK(!VMware::WriteHostClipboard(fake_call, &host, big + 'x'));

	if (sFailures == 0)
		printf("vmware_clipboard_test: all passed\n");
	return sFailures == 0 ? 0 : 1;
}
