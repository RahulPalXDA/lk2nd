// SPDX-License-Identifier: BSD-3-Clause
/*
 * GPIO matrix keypad scanning for lk2nd.
 *
 * Feature phones such as the LYF F220B wire their keypad as a GPIO
 * matrix (rows pulled up, columns driven low) instead of dedicated
 * volume/power GPIO keys. lk2nd's default key handling can only poll
 * single GPIOs, so without this driver no menu navigation key would
 * ever register on such devices.
 *
 * Device tree binding (subnode of the matched lk2nd device node):
 *
 *	lk2nd,matrix-keypad {
 *		compatible = "lk2nd,matrix-keypad";
 *
 *		row-gpios = <&tlmm 97 (GPIO_ACTIVE_LOW | GPIO_PULL_UP)>,
 *			    ...;
 *		col-gpios = <&tlmm 52 GPIO_ACTIVE_LOW>,
 *			    ...;
 *
 *		// Keymap entries: <(row << 24) | (col << 16) | keycode>
 *		lk2nd,keymap = <(0 << 24 | 2 << 16 | KEY_VOLUMEUP)>,
 *			       ...;
 *	};
 */

#include <debug.h>
#include <stdlib.h>

#include <libfdt.h>

#include <lk2nd/device/keys.h>
#include <lk2nd/hw/gpio.h>
#include <lk2nd/util/minmax.h>

#include "device.h"

#define MATRIX_MAX_ROWS	4
#define MATRIX_MAX_COLS	5
#define MATRIX_MAX_KEYS	8

struct lk2nd_matrix_key {
	uint32_t keycode;
	unsigned int row, col;
};

static struct gpiol_desc matrix_rows[MATRIX_MAX_ROWS];
static struct gpiol_desc matrix_cols[MATRIX_MAX_COLS];
static struct lk2nd_matrix_key matrix_keys[MATRIX_MAX_KEYS];
static unsigned int matrix_rows_count, matrix_cols_count, matrix_keys_count;

static int lk2nd_matrix_parse_gpios(const void *dtb, int node,
				    const char *name,
				    struct gpiol_desc *descs,
				    unsigned int max, unsigned int *count)
{
	const fdt32_t *val;
	unsigned int i;
	uint32_t flags;
	int len;

	val = fdt_getprop(dtb, node, name, &len);
	if (len < 0 || len % (3 * sizeof(fdt32_t))) {
		dprintf(CRITICAL, "matrix-keys: Invalid %s: %d\n", name, len);
		return -1;
	}

	*count = min((unsigned int)(len / (3 * sizeof(fdt32_t))), max);

	for (i = 0; i < *count; ++i) {
		flags = fdt32_to_cpu(val[3 * i + 2]);

		descs[i].pin = fdt32_to_cpu(val[3 * i + 1]);
		descs[i].dev = fdt32_to_cpu(val[3 * i]) & 0xff;
		descs[i].active_low = !!(flags & GPIO_ACTIVE_LOW);

		if (gpiol_set_config(&descs[i], flags)) {
			dprintf(CRITICAL, "matrix-keys: Failed to configure %s[%u]\n",
				name, i);
			return -1;
		}
	}

	return 0;
}

static int lk2nd_matrix_keys_init(const void *dtb, int node)
{
	const fdt32_t *val;
	unsigned int i;
	int len;

	if (lk2nd_matrix_parse_gpios(dtb, node, "row-gpios", matrix_rows,
				     ARRAY_SIZE(matrix_rows),
				     &matrix_rows_count) ||
	    lk2nd_matrix_parse_gpios(dtb, node, "col-gpios", matrix_cols,
				     ARRAY_SIZE(matrix_cols),
				     &matrix_cols_count))
		return 0;

	val = fdt_getprop(dtb, node, "lk2nd,keymap", &len);
	if (len < 0 || len % sizeof(fdt32_t) ||
	    len / sizeof(fdt32_t) > MATRIX_MAX_KEYS) {
		dprintf(CRITICAL, "matrix-keys: Invalid lk2nd,keymap: %d\n", len);
		return 0;
	}

	matrix_keys_count = len / sizeof(fdt32_t);
	for (i = 0; i < matrix_keys_count; ++i) {
		uint32_t entry = fdt32_to_cpu(val[i]);

		matrix_keys[i].row = (entry >> 24) & 0xff;
		matrix_keys[i].col = (entry >> 16) & 0xff;
		matrix_keys[i].keycode = entry & 0xffff;
	}

	/*
	 * Park the columns in the released (deasserted) state and the
	 * rows as inputs. gpiol_set_config() above has already applied
	 * the pull-up from the row GPIO flags.
	 */
	for (i = 0; i < matrix_cols_count; ++i)
		gpiol_direction_output(matrix_cols[i], false);
	for (i = 0; i < matrix_rows_count; ++i)
		gpiol_direction_input(matrix_rows[i]);

	dprintf(INFO, "matrix-keys: %u rows, %u cols, %u keys mapped\n",
		matrix_rows_count, matrix_cols_count, matrix_keys_count);

	return 0;
}
LK2ND_DEVICE_INIT("lk2nd,matrix-keypad", lk2nd_matrix_keys_init);

bool lk2nd_matrix_key_pressed(uint32_t keycode)
{
	unsigned int r, c, i, j;

	if (!matrix_keys_count)
		return false;

	for (i = 0; i < matrix_keys_count; ++i)
		if (matrix_keys[i].keycode == keycode)
			break;
	if (i == matrix_keys_count)
		return false;

	/*
	 * Drive one column low at a time and look for a pulled-down
	 * row, which means the key at that (row, col) intersection is
	 * held.
	 */
	for (c = 0; c < matrix_cols_count; ++c) {
		gpiol_direction_output(matrix_cols[c], true);

		for (r = 0; r < matrix_rows_count; ++r) {
			if (!gpiol_is_asserted(matrix_rows[r]))
				continue;

			for (j = 0; j < matrix_keys_count; ++j) {
				if (matrix_keys[j].row == r &&
				    matrix_keys[j].col == c) {
					gpiol_direction_output(matrix_cols[c], false);
					return matrix_keys[j].keycode == keycode;
				}
			}
		}

		gpiol_direction_output(matrix_cols[c], false);
	}

	return false;
}
