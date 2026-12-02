/*
 * USB bench control for Nyx.
 *
 * Copyright (c) 2026 JumpLink
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms and conditions of the GNU General Public License,
 * version 2, as published by the Free Software Foundation.
 *
 * This program is distributed in the hope it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <string.h>
#include <stdlib.h>

#include <bdk.h>

#include "gui.h"
#include "gui_tools.h"
#include "gui_benchctl.h"
#include "../config.h"
#include <libs/lvgl/lvgl.h>

extern volatile boot_cfg_t *b_cfg;
extern volatile nyx_storage_t *nyx_str;

#define BENCH_TASK_MS   10
#define BENCH_RETRY_MS  500
#define BENCH_SEND_MS   3000
#define BENCH_CMD_MAX   128
#define BENCH_REPLY_MAX 4096
#define BENCH_ID_MAX    7

typedef enum
{
	BENCH_OFF = 0, // Gadget is down.
	BENCH_RETRY,   // Gadget is down and starts again after the deadline.
	BENCH_ENUM,    // Attached, waiting for the host to configure it.
	BENCH_IDLE,    // Configured, a read is armed.
	BENCH_SEND     // A reply is in flight.
} bench_state_t;

typedef enum
{
	BENCH_ACT_NONE = 0,
	BENCH_ACT_BOOT,
	BENCH_ACT_UMS_SD,
	BENCH_ACT_REBOOT_RCM,
	BENCH_ACT_POWEROFF
} bench_action_t;

static usb_ops_t bench_ops;
static bool bench_enabled = false;
static bench_state_t bench_state = BENCH_OFF;
static u32 bench_deadline;
static bool bench_was_susp;
static bench_action_t bench_action;
static char bench_boot_id[BENCH_ID_MAX + 1];

static u8 *bench_out_buf = (u8 *)USB_EP_BULK_OUT_BUF_ADDR;
static u8 *bench_in_buf  = (u8 *)USB_EP_BULK_IN_BUF_ADDR;

static void _bench_append(u32 *len, const char *str)
{
	u32 sz = strlen(str);
	if (*len + sz >= BENCH_REPLY_MAX)
		sz = BENCH_REPLY_MAX - 1 - *len;
	memcpy((char *)bench_in_buf + *len, str, sz);
	*len += sz;
}

static void _bench_arm_read()
{
	bench_ops.usb_device_ep1_out_read(bench_out_buf, 512, NULL, 0);
}

static void _bench_start()
{
	if (bench_ops.usb_device_init())
	{
		bench_ops.usbd_end(false, true);
		goto retry;
	}

	if (bench_ops.usb_device_enumerate_begin(USB_GADGET_BENCH))
	{
		bench_ops.usbd_end(true, false);
		goto retry;
	}

	bench_was_susp = false;
	bench_state = BENCH_ENUM;
	return;

retry:
	bench_state = BENCH_RETRY;
	bench_deadline = get_tmr_ms() + BENCH_RETRY_MS;
}

static void _bench_restart()
{
	bench_ops.usbd_end(true, false);
	bench_action = BENCH_ACT_NONE;
	bench_state = BENCH_RETRY;
	bench_deadline = get_tmr_ms() + BENCH_RETRY_MS;
}

// Walks one parsed ini list. Emits ENTRY lines, or looks for 'find' (an id) when it is set.
static bool _bench_scan(link_t *list, u32 *len, const char *find)
{
	LIST_FOREACH_ENTRY(ini_sec_t, sec, list, link)
	{
		if (sec->type != INI_CHOICE || !strcmp(sec->name, "config"))
			continue;

		const char *id = "-";
		LIST_FOREACH_ENTRY(ini_kv_t, kv, &sec->kvs, link)
		{
			if (!strcmp("id", kv->key) && kv->val[0])
			{
				id = kv->val;
				break;
			}
		}

		if (find)
		{
			if (strcmp(id, "-") && !strcmp(id, find))
				return true;
			continue;
		}

		_bench_append(len, "ENTRY ");
		_bench_append(len, id);
		_bench_append(len, " ");
		_bench_append(len, sec->name);
		_bench_append(len, "\n");
	}

	return false;
}

// Returns false if the ini files can't be read. With 'find' set, *found tells if the id exists.
static bool _bench_read_entries(u32 *len, const char *find, bool *found)
{
	*found = false;

	if (sd_mount())
		return false;

	LIST_INIT(ini_main);
	LIST_INIT(ini_dir);

	if (!ini_parse(&ini_main, "bootloader/hekate_ipl.ini", false))
	{
		*found = _bench_scan(&ini_main, len, find);
		ini_free(&ini_main);
	}

	if (!*found && !ini_parse(&ini_dir, "bootloader/ini", true))
	{
		*found = _bench_scan(&ini_dir, len, find);
		ini_free(&ini_dir);
	}

	return true;
}

static void _bench_version(char *out)
{
	char rel = (nyx_str->version >> 24) & 0xFF;
	s_printf(out, "%s%d.%d.%d%c", rel ? "v" : "",
		nyx_str->version & 0xFF, (nyx_str->version >> 8) & 0xFF, (nyx_str->version >> 16) & 0xFF,
		rel > 'a' ? rel : 0);
}

// Parses one command line and writes the reply. Returns the reply length.
static u32 _bench_command(char *line)
{
	u32 len = 0;
	char tmp[64];

	// Strip trailing newline, carriage return and spaces.
	u32 n = strlen(line);
	while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' '))
		line[--n] = 0;

	// Split command word and argument.
	char *arg = line;
	while (*arg && *arg != ' ')
		arg++;
	if (*arg)
	{
		*arg++ = 0;
		while (*arg == ' ')
			arg++;
	}

	if (!strcmp(line, "PING"))
	{
		_bench_append(&len, "OK hekate ");
		_bench_version(tmp);
		_bench_append(&len, tmp);
		_bench_append(&len, "\n");
	}
	else if (!strcmp(line, "INFO"))
	{
		u32 batt = 0;
		_bench_append(&len, "version ");
		_bench_version(tmp);
		_bench_append(&len, tmp);
		_bench_append(&len, "\n");

		if (!max17050_get_property(MAX17050_RepSOC, (int *)&batt))
		{
			s_printf(tmp, "battery %d%%\n", (batt >> 8) & 0xFF);
			_bench_append(&len, tmp);
		}
		_bench_append(&len, "OK\n");
	}
	else if (!strcmp(line, "LIST"))
	{
		bool found;
		if (!_bench_read_entries(&len, NULL, &found))
		{
			len = 0;
			_bench_append(&len, "ERR sd\n");
		}
		else
			_bench_append(&len, "OK\n");
	}
	else if (!strcmp(line, "BOOT"))
	{
		bool found;
		u32 dummy = 0;
		if (!arg[0] || strlen(arg) > BENCH_ID_MAX)
			_bench_append(&len, "ERR bad id\n");
		else if (!_bench_read_entries(&dummy, arg, &found))
			_bench_append(&len, "ERR sd\n");
		else if (!found)
			_bench_append(&len, "ERR unknown id\n");
		else
		{
			strcpy(bench_boot_id, arg);
			bench_action = BENCH_ACT_BOOT;
			_bench_append(&len, "OK\n");
		}
	}
	else if (!strcmp(line, "UMS"))
	{
		if (!strcmp(arg, "SD"))
		{
			bench_action = BENCH_ACT_UMS_SD;
			_bench_append(&len, "OK\n");
		}
		else
			_bench_append(&len, "ERR unsupported target\n");
	}
	else if (!strcmp(line, "MENU"))
		_bench_append(&len, "OK\n");
	else if (!strcmp(line, "REBOOT"))
	{
		if (!strcmp(arg, "RCM"))
		{
			bench_action = BENCH_ACT_REBOOT_RCM;
			_bench_append(&len, "OK\n");
		}
		else
			_bench_append(&len, "ERR unsupported target\n");
	}
	else if (!strcmp(line, "POWEROFF"))
	{
		bench_action = BENCH_ACT_POWEROFF;
		_bench_append(&len, "OK\n");
	}
	else
		_bench_append(&len, "ERR unknown command\n");

	return len;
}

static void _bench_run_action()
{
	bench_action_t action = bench_action;
	bench_action = BENCH_ACT_NONE;

	switch (action)
	{
	case BENCH_ACT_BOOT:
		benchctl_stop();

		// Same path as _launch_hos(): hekate boots the entry by its id.
		b_cfg->boot_cfg = BOOT_CFG_AUTOBOOT_EN | BOOT_CFG_FROM_ID;
		b_cfg->autoboot = 0;
		b_cfg->autoboot_list = 0;
		b_cfg->extra_cfg = 0;
		for (u32 i = 0; i < sizeof(b_cfg->xt_str); i++)
			b_cfg->xt_str[i] = 0;
		// Clear all of id first: a longer id from an earlier r2p must not
		// leave its tail behind and select another entry.
		for (u32 i = 0; i < sizeof(b_cfg->id); i++)
			b_cfg->id[i] = 0;
		for (u32 i = 0; bench_boot_id[i] && i < BENCH_ID_MAX; i++)
			b_cfg->id[i] = bench_boot_id[i];

		void (*main_ptr)() = (void *)nyx_str->hekate;

		sd_end();
		hw_deinit(false);
		(*main_ptr)();
		break;

	case BENCH_ACT_UMS_SD:
		// The UMS box stops the gadget before and resumes it after.
		action_ums_sd(NULL);
		benchctl_resume();
		break;

	case BENCH_ACT_REBOOT_RCM:
		benchctl_stop();
		power_set_state(h_cfg.rcm_patched ? POWER_OFF_REBOOT : REBOOT_RCM);
		break;

	case BENCH_ACT_POWEROFF:
		benchctl_stop();
		power_set_state(POWER_OFF_RESET);
		break;

	default:
		break;
	}
}

static void _bench_task(void *param)
{
	u32 bytes = 0;

	switch (bench_state)
	{
	case BENCH_OFF:
		break;

	case BENCH_RETRY:
		if (get_tmr_ms() >= bench_deadline)
			_bench_start();
		break;

	case BENCH_ENUM:
		if (bench_ops.usb_device_enumerate_poll() == USB_RES_OK)
		{
			_bench_arm_read();
			bench_state = BENCH_IDLE;
		}
		break;

	case BENCH_IDLE:
	{
		bench_ops.usbd_handle_ep0_ctrl_setup(NULL);

		// After a cable pull the pending read is gone. Arm it again on reconnect.
		bool susp = bench_ops.usb_device_get_suspended();
		if (bench_was_susp && !susp)
			_bench_arm_read();
		bench_was_susp = susp;

		int res = bench_ops.usb_device_ep1_poll(USB_DIR_OUT, &bytes);
		if (res == USB_RES_PENDING)
			break;
		if (res)
		{
			_bench_restart();
			break;
		}

		if (!bytes)
		{
			_bench_arm_read();
			break;
		}

		char line[BENCH_CMD_MAX];
		if (bytes >= BENCH_CMD_MAX)
			bytes = BENCH_CMD_MAX - 1;
		memcpy(line, bench_out_buf, bytes);
		line[bytes] = 0;

		u32 len = _bench_command(line);
		if (bench_ops.usb_device_ep1_in_write(bench_in_buf, len, NULL, 0))
		{
			_bench_restart();
			break;
		}

		bench_deadline = get_tmr_ms() + BENCH_SEND_MS;
		bench_state = BENCH_SEND;
		break;
	}

	case BENCH_SEND:
	{
		bench_ops.usbd_handle_ep0_ctrl_setup(NULL);

		int res = bench_ops.usb_device_ep1_poll(USB_DIR_IN, &bytes);
		if (res == USB_RES_PENDING)
		{
			// The host stopped reading. Drop the command and start over.
			if (get_tmr_ms() >= bench_deadline)
				_bench_restart();
			break;
		}
		if (res)
		{
			_bench_restart();
			break;
		}

		bench_state = BENCH_IDLE;
		if (bench_action != BENCH_ACT_NONE)
			_bench_run_action();
		if (bench_state == BENCH_IDLE)
			_bench_arm_read();
		break;
	}
	}
}

void benchctl_init()
{
	if (!h_cfg.bench_control)
		return;

	if (hw_get_chip_id() == GP_HIDREV_MAJOR_T210)
		usb_device_get_ops(&bench_ops);
	else
		xusb_device_get_ops(&bench_ops);

	bench_enabled = true;
	bench_state = BENCH_RETRY;
	bench_deadline = get_tmr_ms();

	lv_task_create(_bench_task, BENCH_TASK_MS, LV_TASK_PRIO_MID, NULL);
}

void benchctl_stop()
{
	if (!bench_enabled || bench_state == BENCH_OFF)
		return;

	// Only a gadget that was started owns the controller.
	if (bench_state != BENCH_RETRY)
		bench_ops.usbd_end(true, false);

	bench_action = BENCH_ACT_NONE;
	bench_state = BENCH_OFF;
}

void benchctl_resume()
{
	if (!bench_enabled || bench_state != BENCH_OFF)
		return;

	bench_state = BENCH_RETRY;
	bench_deadline = get_tmr_ms() + BENCH_RETRY_MS;
}
