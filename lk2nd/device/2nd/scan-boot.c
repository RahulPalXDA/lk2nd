// SPDX-License-Identifier: BSD-3-Clause
/*
 * "oem scan-boot" runs the whole extlinux scan while lk2nd stays in
 * fastboot. boot_linux() applies the final cmdline/DT updates and returns
 * before the kernel jump when lk2nd_scan_only is set, so "fastboot oem
 * log" shows the boot scan and "oem scan-dtb" stages the final DTB.
 */

#include <debug.h>
#include <fastboot.h>
#include <libfdt.h>

#include <lk2nd/boot.h>

extern bool lk2nd_scan_only;
extern void *lk2nd_last_kernel_dtb;

static void cmd_oem_scan_dtb(const char *arg, void *data, unsigned sz)
{
  if (!lk2nd_last_kernel_dtb) {
    fastboot_fail("run oem scan-boot first");
    return;
  }
  fastboot_stage(lk2nd_last_kernel_dtb, fdt_totalsize(lk2nd_last_kernel_dtb));
}
FASTBOOT_REGISTER("oem scan-dtb", cmd_oem_scan_dtb);

static void cmd_oem_scan_boot(const char *arg, void *data, unsigned sz)
{
  lk2nd_scan_only = true;
  dprintf(INFO, "scan-boot: running extlinux scan without booting\n");
  lk2nd_boot();
  lk2nd_scan_only = false;
  dprintf(INFO, "scan-boot: done\n");
  fastboot_okay("");
}
FASTBOOT_REGISTER("oem scan-boot", cmd_oem_scan_boot);
