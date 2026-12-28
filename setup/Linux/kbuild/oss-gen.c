// SPDX-License-Identifier: GPL-2.0-only
/* Run in the driver's source directory. Write one Kbuild target to stdout. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXOPTS 64
#include "../../gen_driver_linux.inc"

int main(int argc, char **argv)
{
	char line[256], bus[16] = "PCI", purpose[256];
	FILE *file;

	if (argc != 3)
		return 1;
	file = fopen(".config", "r");
	if (file) {
		while (fgets(line, sizeof(line), file))
			if (sscanf(line, "bus=%15s", bus) == 1)
				break;
		fclose(file);
	}

	if (!strcmp(argv[1], "header")) {
		generate_linux_header(stdout, argv[2], bus);
	} else {
		file = fopen(".name", "r");
		if (file) {
			if (!fgets(purpose, sizeof(purpose), file))
				return 1;
			purpose[strcspn(purpose, "\r\n")] = 0;
			fclose(file);
		} else {
			snprintf(purpose, sizeof(purpose), "%s", argv[2]);
		}
		generate_linux_module(stdout, argv[2], bus, purpose, ".", ".devices");
	}
	return fclose(stdout) != 0;
}
