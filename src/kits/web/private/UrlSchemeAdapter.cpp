/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */

#include "url_scheme_adapter.h"

#include "logging.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <wpe/webkit.h>


namespace {


std::map<std::string, std::string>&
schemeDirectories()
{
	static std::map<std::string, std::string> sDirectories;
	return sDirectories;
}


std::string
resolvePath(const std::string& base, const std::string& uriPath)
{
	// Strip the scheme and any slashes: "vos-mail:/ui/index.html"
	// maps to "<base>/ui/index.html".
	std::string relative = uriPath;
	size_t schemeEnd = relative.find(':');
	if (schemeEnd != std::string::npos)
		relative = relative.substr(schemeEnd + 1);
	while (!relative.empty() && relative[0] == '/')
		relative.erase(0, 1);

	// Reject traversal and empty paths.
	if (relative.empty())
		return std::string();
	std::stringstream stream(relative);
	std::string component;
	while (std::getline(stream, component, '/')) {
		if (component == ".." || component == ".")
			return std::string();
	}

	std::error_code ec;
	std::filesystem::path baseDir(base);
	std::filesystem::path full = baseDir / relative;
	std::filesystem::path canonical
		= std::filesystem::weakly_canonical(full, ec);
	if (ec)
		return std::string();
	std::filesystem::path canonicalBase
		= std::filesystem::weakly_canonical(baseDir, ec);
	if (ec)
		return std::string();
	std::string canonicalStr = canonical.string();
	std::string baseStr = canonicalBase.string();
	if (canonicalStr.size() <= baseStr.size()
		|| canonicalStr.compare(0, baseStr.size(), baseStr) != 0
		|| canonicalStr[baseStr.size()] != '/') {
		return std::string();
	}
	return canonicalStr;
}


} // namespace


void
SetUriSchemeDirectory(const char* scheme, const char* path)
{
	if (scheme == NULL)
		return;
	schemeDirectories()[scheme] = path != NULL ? path : "";
}


UrlSchemeAdapter::UrlSchemeAdapter()
{
}


UrlSchemeAdapter::~UrlSchemeAdapter()
{
}


void
UrlSchemeAdapter::RegisterSchemes(WebKitWebContext* context)
{
	webkit_web_context_register_uri_scheme(context, "vos-error",
		_HandleVosError, this, nullptr);
	webkit_web_context_register_uri_scheme(context, "vos-about",
		_HandleVosAbout, this, nullptr);

	// Mark custom schemes as secure so mixed-content rules don't block them.
	WebKitSecurityManager* sm =
		webkit_web_context_get_security_manager(context);
	webkit_security_manager_register_uri_scheme_as_secure(sm, "vos-error");
	webkit_security_manager_register_uri_scheme_as_secure(sm, "vos-about");
	webkit_security_manager_register_uri_scheme_as_local(sm, "vos-about");

	// Directory-backed schemes (vos-mail for WebMail's bundled UI).
	for (const auto& entry : schemeDirectories()) {
		if (entry.second.empty())
			continue;
		webkit_web_context_register_uri_scheme(context,
			entry.first.c_str(), _HandleDirectoryScheme, this, nullptr);
		webkit_security_manager_register_uri_scheme_as_secure(
			sm, entry.first.c_str());
		webkit_security_manager_register_uri_scheme_as_local(
			sm, entry.first.c_str());
		webkit_security_manager_register_uri_scheme_as_cors_enabled(
			sm, entry.first.c_str());
	}

	log_info("UrlSchemeAdapter: registered vos-error, vos-about");
}


void
UrlSchemeAdapter::_FinishWithHTML(WebKitURISchemeRequest* request,
	const char* html)
{
	gsize len = (gsize)strlen(html);
	GInputStream* stream = g_memory_input_stream_new_from_data(
		g_memdup2(html, len), len, g_free);
	webkit_uri_scheme_request_finish(request, stream, (gint64)len, "text/html");
	g_object_unref(stream);
}


void
UrlSchemeAdapter::_HandleVosError(WebKitURISchemeRequest* request, gpointer)
{
	_FinishWithHTML(request,
		"<!DOCTYPE html><html><head><title>Error</title></head>"
		"<body style='font-family:sans-serif;text-align:center;padding:2em'>"
		"<h1 style='color:#c00'>Page Load Error</h1>"
		"<p>The page could not be loaded.</p></body></html>");
}


void
UrlSchemeAdapter::_HandleVosAbout(WebKitURISchemeRequest* request, gpointer)
{
	// The search box reads __netplusSearchTemplate, which NetPlus
	// injects as a user script so the page follows the engine from
	// the settings.
	_FinishWithHTML(request,
		"<!DOCTYPE html><html><head><meta charset='utf-8'>"
		"<title>NetPlus</title>"
		"<meta name='viewport' content='width=device-width'>"
		"<style>"
		"body{font-family:sans-serif;text-align:center;margin:0;"
		"padding:4em 1em;color:#222;background:#f4f4f4}"
		"h1{margin:.3em 0 .1em;font-size:2.4em}"
		".ver{color:#777;margin:0 0 2em}"
		"form{margin:0 auto 3em;max-width:34em;display:flex;gap:.4em}"
		"input{flex:1;padding:.6em;font-size:1.05em;border:1px solid #bbb;"
		"border-radius:4px}"
		"button{padding:.6em 1.1em;font-size:1em}"
		".tiles{display:flex;justify-content:center;gap:1.2em;"
		"flex-wrap:wrap}"
		".tiles a{display:flex;flex-direction:column;align-items:center;"
		"justify-content:center;width:7.5em;height:7.5em;background:#fff;"
		"border:1px solid #ddd;border-radius:8px;color:#222;"
		"text-decoration:none;font-size:.95em}"
		".tiles a:hover{background:#e8eef8;border-color:#9ab}"
		".tiles svg{margin-bottom:.3em}"
		"</style></head><body>"
		"<h1>NetPlus</h1>"
		"<svg xmlns='http://www.w3.org/2000/svg' width='96' height='96' viewBox='0 0 64 64'>"
		"<path d='M 32.000 5.000 C 24.015 5.000 16.868 8.441 11.926 13.912 C 11.926 13.912 18.500 14.000 18.500 18.500 C 18.500 23.000 9.500 32.000 9.500 32.000 C 9.500 32.000 9.500 36.500 9.500 36.500 C 9.500 36.500 14.000 36.500 18.500 41.000 C 23.000 45.500 18.500 50.000 18.500 50.000 C 18.500 50.000 23.596 57.654 23.596 57.654 C 26.221 58.493 29.044 59.000 32.000 59.000 C 38.728 59.000 44.882 56.507 49.625 52.426 C 49.625 52.426 45.500 50.000 45.500 50.000 C 45.500 50.000 50.000 41.000 50.000 41.000 C 50.000 41.000 36.500 36.500 36.500 32.000 C 36.500 27.500 45.500 18.500 45.500 18.500 C 45.500 18.500 41.000 14.000 41.000 14.000 C 41.000 14.000 36.213 18.500 36.213 18.500 C 36.213 18.500 32.000 18.500 32.000 18.500 C 32.000 18.500 36.500 14.000 36.500 14.000 C 36.500 14.000 32.000 9.500 32.000 9.500 C 32.000 9.500 39.610 6.081 39.610 6.081 C 37.206 5.375 34.647 5.000 32.000 5.000 Z' fill='rgb(88,186,229)' fill-opacity='1.000'/>"
		"<path d='M 11.926 13.912 C 7.625 18.676 5.000 25.007 5.000 32.000 C 5.000 43.978 12.787 54.147 23.596 57.654 C 23.596 57.654 18.500 50.000 18.500 50.000 C 18.500 50.000 23.000 45.500 18.500 41.000 C 14.000 36.500 9.500 36.500 9.500 36.500 C 9.500 36.500 9.500 32.000 9.500 32.000 C 9.500 32.000 18.500 23.000 18.500 18.500 C 18.500 14.000 11.926 13.912 11.926 13.912 Z' fill='rgb(64,207,104)' fill-opacity='1.000'/>"
		"<path d='M 32.000 18.500 C 32.000 18.500 37.338 18.500 37.338 18.500 C 37.338 18.500 41.000 14.000 41.000 14.000 C 41.000 14.000 45.500 18.500 45.500 18.500 C 45.500 18.500 36.500 27.500 36.500 32.000 C 36.500 36.500 50.000 41.000 50.000 41.000 C 50.000 41.000 45.500 50.000 45.500 50.000 C 45.500 50.000 49.625 52.426 49.625 52.426 C 55.338 47.463 59.000 40.140 59.000 32.000 C 59.000 19.735 50.816 9.390 39.610 6.081 C 39.610 6.081 32.000 9.500 32.000 9.500 C 32.000 9.500 36.500 14.000 36.500 14.000 C 36.500 14.000 32.000 18.500 32.000 18.500 Z' fill='rgb(64,207,104)' fill-opacity='1.000'/>"
		"</svg>"
		"<p class='ver'>Version 0.7</p>"
		"<form onsubmit=\"event.preventDefault();"
		"var t = window.__netplusSearchTemplate"
		" || 'https://duckduckgo.com/?q=%s';"
		"var q = encodeURIComponent(this.q.value);"
		"if (!q) return;"
		"location.href = t.indexOf('%s') >= 0"
		" ? t.replace('%s', q) : t + q;\">"
		"<input name='q' placeholder='Search the web' autofocus>"
		"<button>Search</button>"
		"</form>"
		"<div class='tiles'>"
		"<a href='https://v-os.dev/'>"
		"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 32 32' width='40' height='40'><circle cx='16' cy='16' r='13' fill='none' stroke='#2c7be5' stroke-width='2.4'/><path d='M22 20 L16 9 L10 20' fill='none' stroke='#2c7be5' stroke-width='2.4' stroke-linecap='round' stroke-linejoin='round'/><circle cx='16' cy='23' r='1.9' fill='#2c7be5'/></svg>"
		"V\\OS</a>"
		"<a href='https://docs.v-os.dev/'>"
		"<svg width='40' height='40' viewBox='0 0 24 24' fill='none' stroke='#3a6ea5' stroke-width='1.8' stroke-linejoin='round'><path d='M3 5c3-1.5 6-1.5 9 0v15c-3-1.5-6-1.5-9 0z'/><path d='M21 5c-3-1.5-6-1.5-9 0v15c3-1.5 6-1.5 9 0z'/></svg>"
		"Docs</a>"
		"<a href='https://discourse.v-os.dev/'>"
		"<svg width='40' height='40' viewBox='0 0 24 24' fill='none' stroke='#3a6ea5' stroke-width='1.8' stroke-linejoin='round'><path d='M4 5h16v11H10l-4 4v-4H4z'/><path d='M8 9h8M8 12h5'/></svg>"
		"Forum</a>"
		"<a href='https://v-os.dev/donate/'>"
		"<svg width='40' height='40' viewBox='0 0 24 24' fill='none' stroke='#3a6ea5' stroke-width='1.8' stroke-linejoin='round'><path d='M20.84 4.61a5.5 5.5 0 0 0-7.78 0L12 5.67l-1.06-1.06a5.5 5.5 0 0 0-7.78 7.78l1.06 1.06L12 21.23l7.78-7.78 1.06-1.06a5.5 5.5 0 0 0 0-7.78z'/></svg>"
		"Donate</a>"
		"</div>"
		"</body></html>");
}


const char*
UrlSchemeAdapter::_MimeTypeForPath(const char* path)
{
	const char* extension = strrchr(path, '.');
	if (extension == NULL)
		return "application/octet-stream";
	if (strcmp(extension, ".html") == 0)
		return "text/html; charset=utf-8";
	if (strcmp(extension, ".htm") == 0)
		return "text/html; charset=utf-8";
	if (strcmp(extension, ".js") == 0)
		return "text/javascript; charset=utf-8";
	if (strcmp(extension, ".css") == 0)
		return "text/css; charset=utf-8";
	if (strcmp(extension, ".json") == 0)
		return "application/json; charset=utf-8";
	if (strcmp(extension, ".svg") == 0)
		return "image/svg+xml";
	if (strcmp(extension, ".png") == 0)
		return "image/png";
	if (strcmp(extension, ".jpg") == 0)
		return "image/jpeg";
	if (strcmp(extension, ".jpeg") == 0)
		return "image/jpeg";
	if (strcmp(extension, ".ico") == 0)
		return "image/vnd.microsoft.icon";
	if (strcmp(extension, ".txt") == 0)
		return "text/plain; charset=utf-8";
	if (strcmp(extension, ".woff2") == 0)
		return "font/woff2";
	return "application/octet-stream";
}


void
UrlSchemeAdapter::_FinishWithError(WebKitURISchemeRequest* request)
{
	GError* error = g_error_new(G_FILE_ERROR, G_FILE_ERROR_NOENT,
		"Resource not found");
	webkit_uri_scheme_request_finish_error(request, error);
	g_error_free(error);
}


void
UrlSchemeAdapter::_HandleDirectoryScheme(WebKitURISchemeRequest* request,
	gpointer)
{
	const char* uri = webkit_uri_scheme_request_get_uri(request);
	if (uri == NULL) {
		_FinishWithError(request);
		return;
	}

	// Find the directory registered for this request's scheme.
	std::string uriStr(uri);
	size_t schemeEnd = uriStr.find(':');
	std::string scheme
		= schemeEnd != std::string::npos ? uriStr.substr(0, schemeEnd) : "";
	auto it = schemeDirectories().find(scheme);
	if (it == schemeDirectories().end() || it->second.empty()) {
		_FinishWithError(request);
		return;
	}

	std::string path = resolvePath(it->second, uriStr);
	if (path.empty()) {
		_FinishWithError(request);
		return;
	}

	std::ifstream file(path.c_str(), std::ios::binary);
	if (!file.is_open()) {
		_FinishWithError(request);
		return;
	}
	std::ostringstream buffer;
	buffer << file.rdbuf();
	std::string data = buffer.str();

	gsize length = (gsize)data.size();
	GInputStream* stream = g_memory_input_stream_new_from_data(
		g_memdup2(data.data(), length), length, g_free);
	webkit_uri_scheme_request_finish(request, stream, (gint64)length,
		_MimeTypeForPath(path.c_str()));
	g_object_unref(stream);
}
