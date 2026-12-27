#pragma once
#include "ff.h"
#include "diskio.h"
#include "Arduino.h"
typedef struct {
  DSTATUS (*init)(BYTE); DSTATUS (*status)(BYTE); DRESULT (*read)(BYTE, BYTE*, DWORD, UINT);
  DRESULT (*write)(BYTE, const BYTE*, DWORD, UINT); DRESULT (*ioctl)(BYTE, BYTE, void*);
} ff_diskio_impl_t;
void ff_diskio_register(BYTE pdrv, const ff_diskio_impl_t* impl);
esp_err_t ff_diskio_get_drive(BYTE* out);
