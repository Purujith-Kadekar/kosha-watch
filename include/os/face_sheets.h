#pragma once
// face_sheets.h — the full-screen "sheets" over the watch face: today's tasks and reminders, the quick timer,
// timer controls and a due reminder. They open instantly, work while locked, are read-only towards the planner and
// never touch the vault. Also the planner queries the Tasks / Reminders widgets share with them. UI task only.
#include <stdint.h>
#include "lvgl.h"
#include "os/os_config.h"

struct OsGlanceRow { char title[OS_TITLE_MAX]; char when[16]; int64_t sort; };

// Open tasks for today: not done, and undated, dated today or overdue. Returns how many rows were written;
// *total = how many match.
int os_today_tasks(OsGlanceRow* out, int cap, int* total);
// Enabled reminders (the board's "alarms"), soonest first. todayOnly: only those falling today.
int os_reminders(OsGlanceRow* out, int cap, bool todayOnly, int* total);

// The soonest reminder due within 10 minutes and not dismissed from the face. false = none.
struct OsDue { int32_t id; int64_t at; int minutes; char label[OS_TITLE_MAX]; char time[6]; };
bool os_due_soon(OsDue* out);
void os_due_dismiss(int32_t id, int64_t at);     // hides it from the face row only; it still vibrates when due

void os_sheet_today(lv_obj_t* page);
void os_sheet_quick_timer(lv_obj_t* page);
void os_sheet_timer_control(lv_obj_t* page);
void os_sheet_due(lv_obj_t* page, const OsDue& due);
void os_sheet_ringing(lv_obj_t* page, const char* label);
bool os_sheet_close();                           // true if one was open
bool os_sheet_is_open();
void os_sheet_on_change(void (*fn)(void*), void* ctx);   // called after a sheet opens or closes
