// Copyright 2026, Angelo Scarnà. All rights reserved.
// Distributed under the terms of the MIT License.

#ifndef VMWARE_DETECT_H
#define VMWARE_DETECT_H


#if defined(__x86_64__) || defined(__i386__)
#	include <cpuid.h>
#endif


namespace VMware {


// Must hold before any backdoor access: elsewhere the port read faults.
inline bool
IsGuest()
{
#if defined(__x86_64__) || defined(__i386__)
	unsigned int eax, ebx, ecx, edx;
	if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx) || (ecx & (1U << 31)) == 0)
		return false;

	__cpuid(0x40000000, eax, ebx, ecx, edx);
	// "VMwareVMware"
	return ebx == 0x61774d56 && ecx == 0x4d566572 && edx == 0x65726177;
#else
	return false;
#endif
}


}	// namespace VMware


#endif	// VMWARE_DETECT_H
