#ifndef AKASHA_STATUS_H
#define AKASHA_STATUS_H

#include <stdbool.h>
#include <stddef.h>

/* The overlay's status line: CPU, RAM, GPU, disk, battery. Read straight
 * from /proc, /sys and statvfs (NVML for NVIDIA, if installed), only while
 * the overlay is open. */
struct status {
	unsigned long long cpu_total, cpu_idle; /* last /proc/stat sample */
	bool have_cpu;
	void *nvml; /* dlopen()ed libnvidia-ml, or NULL */
	void *nvml_device;
	bool nvml_tried;
	int (*nvml_utilization)(void *device, unsigned int rates[2]);
};

/* root: "/" normally; tests point it at a directory of fake files */
void status_format(struct status *s, const char *root, char *buf, size_t size);
void status_finish(struct status *s);

#endif
