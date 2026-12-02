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

#ifndef _GUI_BENCHCTL_H_
#define _GUI_BENCHCTL_H_

// Creates the lv_task that services the gadget. Call once after the GUI is up.
void benchctl_init();
// Takes the gadget down. Call before anything else takes the USB controller or leaves Nyx.
void benchctl_stop();
// Brings the gadget up again after benchctl_stop(). No-op if bench control is not enabled.
void benchctl_resume();

#endif
