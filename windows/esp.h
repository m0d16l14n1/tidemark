/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The shared record on the EFI system partition. */
#ifndef TIDEMARK_ESP_H
#define TIDEMARK_ESP_H

#include <windows.h>
#include <stdbool.h>
#include "record.h"

enum esp_state {
    ESP_RECORD,     /* there is a record */
    ESP_EMPTY,      /* the partition can be read and has no (valid) record */
    ESP_HIBERNATED, /* hands off until the next full start, see esp.c */
    ESP_NONE,       /* no EFI system partition known */
    ESP_ERROR,      /* esp_error() says why */
};

/* Where the record is; empty when no EFI system partition is known. */
const wchar_t *esp_path(void);
enum esp_state esp_read(struct record *r);
/* 0 = written and read back. */
DWORD esp_write(int limit, long long at);
DWORD esp_error(void);

#endif
