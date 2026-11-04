#ifndef AKASHA_STATUS_H
#define AKASHA_STATUS_H

#include <stdbool.h>
#include <stddef.h>

/* The overlay's built-in status slots: CPU, RAM, GPU, disk, battery, time.
 * Read straight from /proc, /sys and statvfs (NVML for NVIDIA, if installed),
 * only while the overlay is open. */
struct status {
	unsigned long long cpu_total, cpu_idle; /* last /proc/stat sample */
	bool have_cpu;
	int cpu; /* use between the last two samples, -1 if unknown */
	void *nvml; /* dlopen()ed libnvidia-ml, or NULL */
	void *nvml_device;
	bool nvml_tried;
	int (*nvml_utilization)(void *device, unsigned int rates[2]);
};

/* root: "/" normally; tests point it at a directory of fake files */

/* A new CPU sample; once per refresh, however many cpu slots there are */
void status_tick(struct status *s, const char *root);
/* One slot (cpu, ram, gpu, disk PATH, bat, time FORMAT) into buf; false if
 * it has nothing to show, or isn't a built-in */
bool status_builtin(struct status *s, const char *root, const char *name, const char *arg,
	char *buf, size_t size);
/* The default line (cpu ram gpu disk / bat), after a tick */
void status_format(struct status *s, const char *root, char *buf, size_t size);
void status_finish(struct status *s);
void status_release(struct status *s);

#endif
