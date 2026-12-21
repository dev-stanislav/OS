/* Human-readable names for PCI devices. */
#pragma once

#include <kernel/pci.h>

/* The exact product when known, otherwise its class.  Never NULL. */
const char *pci_describe(const struct pci_device *d);
