/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _B_HTTP_REQUEST_PRIVATE_H_
#define _B_HTTP_REQUEST_PRIVATE_H_


#include <NetworkAddress.h>


namespace BPrivate {

namespace Network {


class BHttpRequest;


/*!	Per-request gate on connect addresses. Called with every candidate
	address just before the request connects to it, retries included;
	return false to refuse the address. A refused address is never
	connected to: the request falls through to the next candidate and
	fails when there is none. The URL host name is left alone, so the
	Host header, TLS SNI and the certificate checks still name the host.
	A filter that only accepts a fixed list pins the request to it.
*/
typedef bool (*BHttpRequestAddressFilter)(const BNetworkAddress& address,
	void* cookie);


/*!	Attaches filter to one request for its whole life, internal retries
	included; passing NULL detaches. The filter and cookie are borrowed:
	they must outlive the request and any copy of it. The filter sees
	whatever address the request would connect to, a proxy included.
*/
extern void BHttpRequestSetAddressFilter(BHttpRequest* request,
	BHttpRequestAddressFilter filter, void* cookie);


}	// namespace Network

}	// namespace BPrivate


#endif	// _B_HTTP_REQUEST_PRIVATE_H_
