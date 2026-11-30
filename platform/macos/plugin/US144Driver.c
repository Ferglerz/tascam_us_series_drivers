// SPDX-License-Identifier: GPL-2.0-only

#if defined(__APPLE__) && defined(US144_DRIVER_KEXT)

#include <IOKit/IOLib.h>
#include <IOKit/usb/IOUSBFamily.h>

/* Minimal IOKit driver entry points for bundle packaging; USB logic lives in the daemon. */

kern_return_t US144Driver_start(IOService *provider)
{
	(void)provider;
	IOLog("US144Driver: start (stub)\n");
	return kIOReturnSuccess;
}

void US144Driver_stop(IOService *provider)
{
	(void)provider;
	IOLog("US144Driver: stop (stub)\n");
}

#else

#include <stdio.h>

int main(void)
{
	puts("US144Driver stub (non-Apple build)");
	return 0;
}

#endif
