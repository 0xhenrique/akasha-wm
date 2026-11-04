#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>
#include "status.h"

static FILE *open_at(const char *root, const char *path) {
	char full[4096];
	snprintf(full, sizeof(full), "%s%s", strcmp(root, "/") ? root : "", path);
	return fopen(full, "r");
}

/* Busy share of CPU time since the previous sample, or -1 the first time */
static int cpu_percent(struct status *s, const char *root) {
	FILE *f = open_at(root, "/proc/stat");
	if (!f) {
		return -1;
	}
	unsigned long long v[8] = { 0 };
	int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
		&v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
	fclose(f);
	if (n < 4) {
		return -1;
	}
	unsigned long long total = 0, idle = v[3] + v[4]; /* idle + iowait */
	for (int i = 0; i < 8; i++) {
		total += v[i];
	}
	int percent = -1;
	if (s->have_cpu && total > s->cpu_total) {
		unsigned long long dt = total - s->cpu_total;
		unsigned long long di = idle >= s->cpu_idle ? idle - s->cpu_idle : 0;
		percent = di >= dt ? 0 : (int)((dt - di) * 100 / dt);
	}
	s->cpu_total = total;
	s->cpu_idle = idle;
	s->have_cpu = true;
	return percent;
}

static bool mem_gib(const char *root, double *used, double *total) {
	FILE *f = open_at(root, "/proc/meminfo");
	if (!f) {
		return false;
	}
	unsigned long long kb, mem_total = 0, available = 0;
	bool have_total = false, have_available = false;
	char key[64];
	while (fscanf(f, "%63s %llu kB\n", key, &kb) == 2) {
		if (strcmp(key, "MemTotal:") == 0) {
			mem_total = kb;
			have_total = true;
		} else if (strcmp(key, "MemAvailable:") == 0) {
			available = kb;
			have_available = true;
		}
	}
	fclose(f);
	if (!have_total || !have_available || available > mem_total) {
		return false;
	}
	*total = mem_total / 1048576.0;
	*used = (mem_total - available) / 1048576.0;
	return true;
}

/* NVML, loaded at run time so akasha doesn't depend on the NVIDIA driver */
static void nvml_load(struct status *s) {
	s->nvml_tried = true;
	void *lib = dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_LOCAL);
	if (!lib) {
		return;
	}
	int (*init)(void) = (int (*)(void))dlsym(lib, "nvmlInit_v2");
	int (*handle)(unsigned int, void **) =
		(int (*)(unsigned int, void **))dlsym(lib, "nvmlDeviceGetHandleByIndex_v2");
	s->nvml_utilization = (int (*)(void *, unsigned int[2]))
		dlsym(lib, "nvmlDeviceGetUtilizationRates");
	if (!init || !handle || !s->nvml_utilization || init() != 0 ||
			handle(0, &s->nvml_device) != 0) {
		dlclose(lib);
		s->nvml_utilization = NULL;
		return;
	}
	s->nvml = lib;
}

static int gpu_percent(struct status *s, const char *root) {
	if (!s->nvml_tried && strcmp(root, "/") == 0) {
		nvml_load(s);
	}
	unsigned int rates[2]; /* struct nvmlUtilization_t { gpu, memory } */
	if (s->nvml && s->nvml_utilization(s->nvml_device, rates) == 0) {
		return rates[0];
	}
	/* amdgpu (and some others) report it in sysfs */
	char path[4096];
	snprintf(path, sizeof(path), "%s/sys/class/drm", strcmp(root, "/") ? root : "");
	DIR *d = opendir(path);
	int percent = -1;
	struct dirent *e;
	while (d && percent < 0 && (e = readdir(d))) {
		if (strncmp(e->d_name, "card", 4) != 0 || strchr(e->d_name, '-')) {
			continue;
		}
		char file[512];
		snprintf(file, sizeof(file), "/sys/class/drm/%s/device/gpu_busy_percent", e->d_name);
		FILE *f = open_at(root, file);
		if (f) {
			if (fscanf(f, "%d", &percent) != 1) {
				percent = -1;
			}
			fclose(f);
		}
	}
	if (d) {
		closedir(d);
	}
	return percent;
}

static int battery(const char *root, bool *charging) {
	char path[4096];
	snprintf(path, sizeof(path), "%s/sys/class/power_supply", strcmp(root, "/") ? root : "");
	DIR *d = opendir(path);
	int percent = -1;
	struct dirent *e;
	while (d && percent < 0 && (e = readdir(d))) {
		if (strncmp(e->d_name, "BAT", 3) != 0) {
			continue;
		}
		char file[512];
		snprintf(file, sizeof(file), "/sys/class/power_supply/%s/capacity", e->d_name);
		FILE *f = open_at(root, file);
		if (!f) {
			continue;
		}
		if (fscanf(f, "%d", &percent) != 1) {
			percent = -1;
		}
		fclose(f);
		snprintf(file, sizeof(file), "/sys/class/power_supply/%s/status", e->d_name);
		char state[32] = "";
		if ((f = open_at(root, file))) {
			if (fscanf(f, "%31s", state) != 1) {
				state[0] = '\0';
			}
			fclose(f);
		}
		*charging = strcmp(state, "Charging") == 0;
	}
	if (d) {
		closedir(d);
	}
	return percent;
}

void status_tick(struct status *s, const char *root) {
	s->cpu = cpu_percent(s, root);
}

static bool disk_free(const char *root, const char *path, char *buf, size_t size) {
	char full[4096];
	snprintf(full, sizeof(full), "%s%s", strcmp(root, "/") ? root : "",
		strcmp(root, "/") && strcmp(path, "/") == 0 ? "" : path);
	struct statvfs fs;
	if (statvfs(full, &fs) != 0 || fs.f_blocks == 0) {
		return false;
	}
	/* "Disk" for /, the path for any other */
	const char *label = strcmp(path, "/") == 0 ? "Disk" : path;
	double free_gib = (double)fs.f_bavail * fs.f_frsize / 1073741824.0;
	snprintf(buf, size, free_gib >= 100 ? "%s %.0fG free" : "%s %.1fG free", label, free_gib);
	return true;
}

bool status_builtin(struct status *s, const char *root, const char *name, const char *arg,
		char *buf, size_t size) {
	buf[0] = '\0';
	if (strcmp(name, "cpu") == 0) {
		if (s->cpu < 0) {
			return false;
		}
		snprintf(buf, size, "CPU %d%%", s->cpu);
	} else if (strcmp(name, "ram") == 0) {
		double used, total;
		if (!mem_gib(root, &used, &total)) {
			return false;
		}
		snprintf(buf, size, "RAM %.1f/%.1fG", used, total);
	} else if (strcmp(name, "gpu") == 0) {
		int gpu = gpu_percent(s, root);
		if (gpu < 0) {
			return false;
		}
		snprintf(buf, size, "GPU %d%%", gpu);
	} else if (strcmp(name, "disk") == 0) {
		return disk_free(root, arg && *arg ? arg : "/", buf, size);
	} else if (strcmp(name, "bat") == 0) {
		bool charging = false;
		int bat = battery(root, &charging);
		if (bat < 0) {
			return false;
		}
		snprintf(buf, size, "BAT %d%%%s", bat, charging ? "+" : "");
	} else if (strcmp(name, "time") == 0) {
		time_t now = time(NULL);
		struct tm tm;
		if (!localtime_r(&now, &tm) ||
				strftime(buf, size, arg && *arg ? arg : "%H:%M", &tm) == 0) {
			buf[0] = '\0';
			return false;
		}
	} else {
		return false;
	}
	return buf[0] != '\0';
}

void status_format(struct status *s, const char *root, char *buf, size_t size) {
	static const char *const names[] = { "cpu", "ram", "gpu", "disk", "bat" };
	size_t len = 0;
	buf[0] = '\0';
	status_tick(s, root);
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && len < size; i++) {
		char part[256];
		if (status_builtin(s, root, names[i], "/", part, sizeof(part))) {
			len += snprintf(buf + len, size - len, "%s%s", len ? "    " : "", part);
		}
	}
}

void status_finish(struct status *s) {
	if (s->nvml) {
		int (*shutdown)(void) = (int (*)(void))dlsym(s->nvml, "nvmlShutdown");
		if (shutdown) {
			shutdown();
		}
		dlclose(s->nvml);
		s->nvml = NULL;
	}
}

/* NVML (and the libcuda it loads) is ~15 MB: let it go while nobody looks.
 * The next gpu reading loads it again. */
void status_release(struct status *s) {
	status_finish(s);
	s->nvml_tried = false;
}
