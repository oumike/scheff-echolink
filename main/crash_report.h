#pragma once

// Crash reports on the microSD card, for faults that don't happen at the desk
// with a serial cable attached. ESP32 builds only.
//
// Every ESP_LOG line is also kept in a ring buffer in RAM that survives a
// panic or watchdog reset. After a crash, watchdog or brownout reset the next
// boot writes, to /sdcard/crash/:
//   NNNN-crash.txt  reset reason, firmware, the panic summary and the log
//                   lines leading up to the reset
//   NNNN-core.elf   the raw ESP-IDF core dump from the flash partition

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include "esp_err.h"

// Hooks logging and takes the previous boot's log if it ended in a crash.
// Call first thing in app_main.
void crash_report_init(void);

// Writes any pending crash report in the background. Call once the board
// (and its microSD card bus) is up.
void crash_report_start(void);

// After a crash reset: a short message for the screen, saying why and where
// the report goes. Returns false after a normal boot.
bool crash_report_notice(char *out, size_t size);

// Console: prints the reset reason and report status, retrying a pending
// crash report.
void crash_report_print_status(void);

// Web config: every report file on the card. Fails if there is no card.
typedef void (*crash_report_file_cb)(void *ctx, const char *name, long size);
esp_err_t crash_report_list(crash_report_file_cb cb, void *ctx);

// Opens a report by its file name for reading; NULL for a missing or invalid
// name.
FILE *crash_report_open(const char *name);

// Deletes every report; returns how many files went.
int crash_report_delete_all(void);

const char *crash_report_last_reset(void);
