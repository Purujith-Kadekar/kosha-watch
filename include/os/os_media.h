#pragma once
// os_media.h - the second SD partition ("MP3": FAT32), mounted by sd_manager at OS_MEDIA_ROOT.
// os_fs paths starting with "@mp3/" live there. exFAT is NOT supported (FF_FS_EXFAT is 0 in ESP-IDF).
#define OS_MEDIA_ROOT "/mp3"      // POSIX path of the mounted second partition
bool os_media_mounted();          // false if no card or no partition
void os_media_set_mounted(bool on);   // sd_manager (and host tests) only
