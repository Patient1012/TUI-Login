#ifndef CONFIG_H
#define CONFIG_H

#include <stddef.h>

/* Load the last used username into buf. Returns 0 on success (including
 * when no saved username exists, in which case buf is set to an empty
 * string), or -1 on error. */
int config_load_username(char *buf, size_t buf_size);

/* Save the last used username. Returns 0 on success, -1 on error. */
int config_save_username(const char *username);

#endif
