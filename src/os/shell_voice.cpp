// Voice unlock screens: the listening page after the PIN, and Settings > Voice unlock (on/off, enrol, test, delete).
// Every path that leaves a page or cancels stops the microphone; the del callbacks are the backstop.
#include "os/shell.h"
#include "os/os_port.h"
#include "os/os_util.h"
#include "os/voice_notes.h"
#include "os/os_hardware.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "ux_backend.h"
#include <stdio.h>
#include <string.h>

namespace {
const uint32_t ACCEPT_SHOW_MS = 600;
const int ENROLL_SAMPLES_PCM = OS_VOICE_RATE / 1000 * OS_CFG_ENROLL_SAMPLE_MS;

lv_obj_t* centred(lv_obj_t* page, const char* text, const lv_font_t* f, lv_color_t c, int y) {
  lv_obj_t* l = ux_label(page, text, f, c);
  lv_obj_set_width(l, UX_W - 40); lv_obj_set_pos(l, 20, y);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  return l;
}
void set_text(lv_obj_t* l, const char* t) { if (strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t); }
void show(lv_obj_t* o, bool on) { if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }
lv_obj_t* button(lv_obj_t* page, const char* text, int y, UxTapFn fn, void* ctx, bool secondary = false) {
  lv_obj_t* b = os_pill_button(page, text, 290, fn, ctx);
  lv_obj_set_height(b, 52); lv_obj_set_pos(b, (UX_W - 290) / 2, y);
  if (secondary) { lv_obj_set_style_bg_color(b, ux_pal.surface2, 0); lv_obj_set_style_text_color(lv_obj_get_child(b, 0), ux_pal.text, 0); }
  return b;
}

// ═══ the listening page (locked watch, PIN already accepted) ═════════════════
struct Listen {
  PinPadDone done; uint32_t gen, acceptedAt; int want; bool finished;   // want: 1 cancel, 2 recovery, 3 retry
  lv_obj_t *arc, *count, *status, *retry, *cancel, *recovery;
  lv_timer_t* tick;
};

void listen_render(Listen* v) {
  const bool accepted = unlockChain.step() == OsUnlockStep::Accepted;
  const OsListen s = unlockChain.listen();
  const bool live = !accepted && s == OsListen::Listening;
  char num[8] = ""; const char* msg = ""; char tries[48];
  lv_color_t col = ux_pal.accent;
  uint32_t left = unlockChain.remainingMs(os_millis());
  if (accepted) { msg = "Voice accepted"; col = ux_pal.ok; snprintf(num, sizeof num, "OK"); }
  else if (live && unlockChain.engine() && !unlockChain.engine()->listening()) { msg = "Starting, wait..."; }
  else if (live) { msg = "Listening"; snprintf(num, sizeof num, "%u", (unsigned)((left + 999) / 1000)); }
  else if (s == OsListen::Unavailable) { msg = "Voice unavailable.\nUse your recovery code."; col = ux_pal.warn; }
  else {
    col = ux_pal.danger;
    // Without the voiceprint check a missed wake word always runs the whole window, so an early end is a fault.
    const char* what = s == OsListen::TimedOut ? "Timed out" : OS_CFG_VOICE_SPEAKER ? "Not recognised" : "Voice engine error";
    if (unlockChain.triesLeft()) snprintf(tries, sizeof tries, "%s\n%d %s left", what, unlockChain.triesLeft(), unlockChain.triesLeft() == 1 ? "try" : "tries");
    else snprintf(tries, sizeof tries, "%s\nNo tries left", what);
    msg = tries;
  }
  set_text(v->count, num); set_text(v->status, msg);
  lv_obj_set_style_text_color(v->status, live ? ux_pal.text2 : col, 0);
  lv_obj_set_style_arc_color(v->arc, col, LV_PART_INDICATOR);
  lv_arc_set_value(v->arc, live ? (int)(left * 1000 / OS_CFG_VOICE_WINDOW_MS) : 1000);
  // the ring breathes while listening (the engine interface gives no microphone level)
  int w = live ? 14 + (int)((os_millis() / 60) % 8 < 4 ? (os_millis() / 60) % 8 : 8 - (os_millis() / 60) % 8) * 2 : 14;
  lv_obj_set_style_arc_width(v->arc, w, LV_PART_INDICATOR);
  show(v->retry, !accepted && (s == OsListen::Rejected || s == OsListen::TimedOut) && unlockChain.triesLeft() > 0);
  show(v->cancel, !accepted); show(v->recovery, !accepted);
}

void listen_tick(lv_timer_t* t) {
  Listen* v = (Listen*)lv_timer_get_user_data(t);
  if (v->finished || v->gen != unlockChain.generation()) return;
  const int want = v->want; v->want = 0;
  if (want == 1) { unlockChain.abort(); ux_nav_pop_to(1); return; }              // deletes this page
  if (want == 2 && unlockChain.step() == OsUnlockStep::Voice) {
    PinPadDone d = v->done;
    unlockChain.useRecovery();
    ux_nav_pop_to(1);                                                            // deletes this page
    ux_nav_push(os_pinpad_page(PinPadMode::Recovery, "Recovery code", d, nullptr));
    return;
  }
  if (want == 3) unlockChain.retry();
  if (unlockChain.step() == OsUnlockStep::Accepted) {
    if (!v->acceptedAt) { v->acceptedAt = os_millis() | 1; ux_backend().beep(UxBeep::Ok); os_haptic(OsHaptic::Ok); }
    else if ((uint32_t)(os_millis() - v->acceptedAt) >= ACCEPT_SHOW_MS) {
      v->finished = true; unlockChain.finish(); v->done(true, "", nullptr);
      return;
    }
  }
  if (unlockChain.step() == OsUnlockStep::Voice || unlockChain.step() == OsUnlockStep::Accepted) listen_render(v);
}

void listen_del(lv_event_t* e) {
  Listen* v = (Listen*)lv_event_get_user_data(e);
  lv_timer_delete(v->tick);
  const OsUnlockStep s = unlockChain.generation() == v->gen ? unlockChain.step() : OsUnlockStep::Idle;
  if (s == OsUnlockStep::Voice || s == OsUnlockStep::Accepted) unlockChain.abort();   // back swipe etc.
  delete v;
}

// ═══ settings ════════════════════════════════════════════════════════════════
int g_base = 0;                       // nav depth of the voice settings page
struct Menu { lv_obj_t* body; lv_timer_t* tick; uint32_t sig; };
enum class Kind : uint8_t { Enrol, Test };
struct Sess {
  Kind kind; bool running, done; int samples, got; uint32_t t0;
  int16_t* pcm; lv_obj_t *status, *info, *bar, *btn; lv_timer_t* tick;
};
Sess* g_s = nullptr;

OsVoiceEngine* engine() { return unlockChain.engine(); }
OsSpeakerVerifier* speaker() { return unlockChain.speaker(); }
bool enrolled() { return speaker() && speaker()->enrolled(); }
bool voiceprintOk() { return !OS_CFG_VOICE_SPEAKER || enrolled(); }

void stop_audio(Sess* s) {
  if (!s->running) return;
  s->running = false;
  if (s->kind == Kind::Test) { if (engine()) engine()->stop(); }
  else if (os_shell_mic()) os_shell_mic()->stop();
  if (s->pcm) { os_secure_zero(s->pcm, ENROLL_SAMPLES_PCM * sizeof(int16_t)); os_free_bulk(s->pcm); s->pcm = nullptr; }
}
void sess_button(Sess* s, const char* t) { lv_label_set_text(lv_obj_get_child(s->btn, 0), t); show(s->btn, true); }
void sess_idle(Sess* s, const char* msg, const char* btn) {
  stop_audio(s);
  set_text(s->status, msg); lv_bar_set_value(s->bar, 0, LV_ANIM_OFF); sess_button(s, btn);
}
void enrol_info(Sess* s) {
  char t[48]; snprintf(t, sizeof t, "Sample %d of %d", s->samples + 1, OS_CFG_ENROLL_SAMPLES); set_text(s->info, t);
}
void test_info(Sess* s) {
  char t[48]; snprintf(t, sizeof t, "%d of %d practice unlocks", os_vu_practice(), OS_CFG_VOICE_PRACTICE); set_text(s->info, t);
}

void recovery_done(bool ok, const char* code, void*) {
  if (!ok) { ux_nav_pop_to(g_base); return; }
  const bool saved = osRecovery.replace(code) == OsPinStatus::Ok;
  ux_nav_pop_to(g_base);
  ux_toast(saved ? "Recovery code saved" : "Could not save code", saved ? UX_TOAST_OK : UX_TOAST_ERROR);
}

void sess_tap(void* ctx) {
  Sess* s = (Sess*)ctx;
  if (s->running) return;
  if (s->done) {
    if (!osRecovery.usable()) ux_nav_push(os_pinpad_page(PinPadMode::SetRecovery, "Recovery code", recovery_done, nullptr));
    else ux_nav_pop();
    return;
  }
  if (s->kind == Kind::Test) {
    if (!voiceprintOk() || !engine() || !engine()->available()) { sess_idle(s, "Voice unavailable", "Try again"); return; }
    s->running = true; s->t0 = os_millis();
    engine()->startListening(OS_CFG_VOICE_WINDOW_MS);
  } else {
    MicSource* mic = os_shell_mic();
    if (!mic || voiceNotes.state() == OsVoiceState::Recording) { sess_idle(s, "Microphone unavailable", "Try again"); return; }
    if (s->samples == 0) {                                   // a new enrolment replaces the old voiceprint
      if (!os_vu_reset()) { sess_idle(s, "Storage error", "Try again"); return; }
      speaker()->erase();
    }
    s->pcm = (int16_t*)os_alloc_bulk(ENROLL_SAMPLES_PCM * sizeof(int16_t));
    if (!s->pcm) { sess_idle(s, "Out of memory", "Try again"); return; }
    if (!mic->start()) { os_free_bulk(s->pcm); s->pcm = nullptr; sess_idle(s, "Microphone unavailable", "Try again"); return; }
    s->running = true; s->got = 0; s->t0 = os_millis();
  }
  set_text(s->status, s->kind == Kind::Test ? "Starting, wait..." : "Listening"); show(s->btn, false);
}

void enrol_sample_done(Sess* s) {
  MicSource* mic = os_shell_mic();
  mic->stop();
  while (s->got < ENROLL_SAMPLES_PCM) { int n = mic->read(s->pcm + s->got, ENROLL_SAMPLES_PCM - s->got); if (n <= 0) break; s->got += n; }
  if (s->got < ENROLL_SAMPLES_PCM / 2) { sess_idle(s, "The microphone gave no audio", "Try again"); return; }
  if (!speaker()->enrollSample(s->pcm, (size_t)s->got)) { os_haptic(OsHaptic::Error); sess_idle(s, "Too quiet or noisy", "Try again"); return; }
  os_haptic(OsHaptic::Ok);
  if (++s->samples < OS_CFG_ENROLL_SAMPLES) { enrol_info(s); sess_idle(s, "Good", "Next sample"); return; }
  if (!speaker()->finishEnrollment()) { s->samples = 0; speaker()->erase(); enrol_info(s); sess_idle(s, "Enrolment failed", "Start again"); return; }
  s->done = true;
  set_text(s->info, osRecovery.usable() ? "Now run Test 3 times" : "Next: a recovery code");
  sess_idle(s, "Voice saved", osRecovery.usable() ? "Done" : "Set recovery code");
}

void sess_tick(lv_timer_t* t) {
  Sess* s = (Sess*)lv_timer_get_user_data(t);
  if (!s->running) return;
  const uint32_t el = os_millis() - s->t0;
  if (s->kind == Kind::Test) {
    int r = engine()->poll();
    if (r == 0 && engine()->listening()) set_text(s->status, "Listening");
    const bool over = el > OS_CFG_VOICE_WINDOW_MS + 500;
    lv_bar_set_value(s->bar, el < OS_CFG_VOICE_WINDOW_MS ? (int)(el * 100 / OS_CFG_VOICE_WINDOW_MS) : 100, LV_ANIM_OFF);
    if (r == 1 && !over) {
      const bool saved = os_vu_practice_passed();
      os_haptic(OsHaptic::Ok); sess_idle(s, saved ? "Accepted" : "Storage error", "Test again"); test_info(s);
    } else if (r < 0 || over) { os_haptic(OsHaptic::Error); sess_idle(s, el + 100 >= OS_CFG_VOICE_WINDOW_MS ? "Timed out" : OS_CFG_VOICE_SPEAKER ? "Not recognised" : "Voice engine error", "Try again"); }
    return;
  }
  while (s->got < ENROLL_SAMPLES_PCM) { int n = os_shell_mic()->read(s->pcm + s->got, ENROLL_SAMPLES_PCM - s->got); if (n <= 0) break; s->got += n; }
  lv_bar_set_value(s->bar, (int)((int64_t)s->got * 100 / ENROLL_SAMPLES_PCM), LV_ANIM_OFF);
  if (s->got >= ENROLL_SAMPLES_PCM || el > OS_CFG_ENROLL_SAMPLE_MS + 1500) enrol_sample_done(s);
}

void sess_del(lv_event_t* e) {
  Sess* s = (Sess*)lv_event_get_user_data(e);
  stop_audio(s); lv_timer_delete(s->tick);
  if (g_s == s) g_s = nullptr;
  delete s;
}

void sess_open(Kind kind) {
  Sess* s = new Sess(); memset(s, 0, sizeof *s); s->kind = kind; g_s = s;
  lv_obj_t* p = ux_nav_new_page();
  centred(p, kind == Kind::Enrol ? "Enrol my voice" : "Test", UX_F_SMALL, ux_pal.text3, 36);
  centred(p, "Say: Hi ESP", UX_F_HEAD, ux_pal.text, 86);
  s->info = centred(p, "", UX_F_SMALL, ux_pal.text2, 158);
  s->bar = lv_bar_create(p); lv_obj_set_size(s->bar, 290, 14); lv_obj_set_pos(s->bar, (UX_W - 290) / 2, 214);
  lv_obj_set_style_bg_color(s->bar, ux_pal.surface2, LV_PART_MAIN); lv_obj_set_style_bg_opa(s->bar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(s->bar, ux_pal.accent, LV_PART_INDICATOR);
  s->status = centred(p, "Quiet room, watch on your wrist", UX_F_SMALL, ux_pal.text2, 254);
  s->btn = button(p, "Start", 370, sess_tap, s);
  if (kind == Kind::Enrol) enrol_info(s); else test_info(s);
  s->tick = lv_timer_create(sess_tick, 30, s);
  lv_obj_add_event_cb(p, sess_del, LV_EVENT_DELETE, s);
  ux_nav_push(p);
}

uint32_t menu_sig() {
  return 1u | (os_vu_required() ? 2u : 0) | (osRecovery.usable() ? 4u : 0) | (enrolled() ? 8u : 0) | ((uint32_t)os_vu_practice() << 4);
}
void toggle_tap(void*) {
  const bool on = !os_vu_required();
  if (os_vu_set_required(on, engine(), speaker())) { ux_toast(on ? "Voice unlock on" : "Voice unlock off", UX_TOAST_OK); return; }
  const char* why = !on ? "Could not save" : !voiceprintOk() ? "Enrol your voice first" : !osRecovery.usable() ? "Set a recovery code first"
                  : os_vu_practice() < OS_CFG_VOICE_PRACTICE ? "Pass the test 3 times first" : "Voice unavailable";
  ux_toast(why, UX_TOAST_ERROR);
}
void enrol_tap(void*) { if (engine() && speaker()) sess_open(Kind::Enrol); else ux_toast("Voice model not available", UX_TOAST_ERROR); }
void test_tap(void*) {
  if (!voiceprintOk()) ux_toast("Enrol your voice first", UX_TOAST_ERROR);
  else if (!engine() || !engine()->available()) ux_toast("Voice unavailable", UX_TOAST_ERROR);
  else sess_open(Kind::Test);
}
void code_tap(void*) { ux_nav_push(os_pinpad_page(PinPadMode::SetRecovery, "Recovery code", recovery_done, nullptr)); }
void delete_yes() { const bool ok = os_vu_delete(speaker()); ux_toast(ok ? "Voice deleted" : "Could not delete", ok ? UX_TOAST_OK : UX_TOAST_ERROR); }
void delete_tap(void*) { ux_confirm("Delete my voice?", "Also turns voice unlock off and removes the recovery code", delete_yes, "DELETE"); }

void menu_fill(Menu* m) {
  lv_obj_clean(m->body);
  auto row = [m](const char* t, const char* sub, const char* icon, lv_color_t c, UxTapFn fn) { ux_tappable(os_row(m->body, t, sub, icon, c), fn, nullptr); };
  char n[32]; snprintf(n, sizeof n, "%d of %d passed", os_vu_practice(), OS_CFG_VOICE_PRACTICE);
  const bool on = os_vu_required();
  row("Voice unlock", on ? "On" : "Off", on ? UX_I_LOCK : UX_I_UNLOCK, on ? ux_pal.ok : ux_pal.text3, toggle_tap);
  if (OS_CFG_VOICE_SPEAKER) row("Enrol my voice", enrolled() ? "Enrolled" : "Not enrolled", UX_I_USER, ux_pal.accent, enrol_tap);
  row("Test", n, UX_I_CHECK, ux_pal.accent, test_tap);
  row("Recovery code", osRecovery.usable() ? "Set" : "Not set", UX_I_KEY, ux_pal.accent, code_tap);
  if (OS_CFG_VOICE_SPEAKER) row("Delete my voice", "", UX_I_TRASH, ux_pal.danger, delete_tap);
  m->sig = menu_sig();
}
void menu_open() {
  Menu* m = new Menu();
  lv_obj_t* p = os_app_page("Voice"); m->body = os_scroll_body(p);
  menu_fill(m);
  m->tick = lv_timer_create([](lv_timer_t* t) { Menu* mm = (Menu*)lv_timer_get_user_data(t); if (mm->sig != menu_sig()) menu_fill(mm); }, 300, m);
  lv_obj_add_event_cb(p, [](lv_event_t* e) { Menu* mm = (Menu*)lv_event_get_user_data(e); lv_timer_delete(mm->tick); delete mm; }, LV_EVENT_DELETE, m);
  g_base = ux_nav_depth() + 1;
  ux_nav_push(p);
}
void pin_done(bool ok, const char*, void*) {
  ux_nav_pop_to(g_base);
  if (ok && osSecurity.unlocked()) menu_open();
}
}  // namespace

lv_obj_t* os_voice_unlock_page(PinPadDone done) {
  Listen* v = new Listen(); memset(v, 0, sizeof *v); v->done = done; v->gen = unlockChain.generation();
  lv_obj_t* p = ux_nav_new_page();
  centred(p, "Say: Hi ESP", UX_F_HEAD, ux_pal.text, 34);
  v->arc = lv_arc_create(p); lv_obj_set_size(v->arc, 188, 188); lv_obj_set_pos(v->arc, (UX_W - 188) / 2, 86);
  lv_arc_set_rotation(v->arc, 270); lv_arc_set_bg_angles(v->arc, 0, 360); lv_arc_set_range(v->arc, 0, 1000);
  lv_obj_remove_style(v->arc, nullptr, LV_PART_KNOB); lv_obj_remove_flag(v->arc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_color(v->arc, ux_pal.surface2, LV_PART_MAIN);
  v->count = ux_label(v->arc, "", UX_F_BIG, ux_pal.text); lv_obj_center(v->count);
  v->status = centred(p, "", UX_F_SMALL, ux_pal.text2, 280);
  v->retry = button(p, "Retry", 338, [](void* c) { ((Listen*)c)->want = 3; }, v);
  v->recovery = button(p, "Use recovery code", 394, [](void* c) { ((Listen*)c)->want = 2; }, v, true);
  v->cancel = button(p, "Cancel", 448, [](void* c) { ((Listen*)c)->want = 1; }, v, true);
  lv_obj_set_height(v->retry, 48); lv_obj_set_height(v->recovery, 46); lv_obj_set_height(v->cancel, 46);
  listen_render(v);
  v->tick = lv_timer_create(listen_tick, 50, v);
  lv_obj_add_event_cb(p, listen_del, LV_EVENT_DELETE, v);
  return p;
}

void os_voice_settings_open() {
  if (!osSecurity.unlocked()) return;
  g_base = ux_nav_depth();
  ux_nav_push(os_pinpad_page(PinPadMode::Verify, "Enter PIN", pin_done, nullptr));
}

bool os_voice_mic_active() {
  const OsUnlockStep s = unlockChain.step();
  return (s == OsUnlockStep::Voice && unlockChain.listen() == OsListen::Listening) || s == OsUnlockStep::Accepted || (g_s && g_s->running);
}

void os_voice_cancel(bool includeRecovery) {
  if (g_s && g_s->running) sess_idle(g_s, "Stopped", "Try again");
  const OsUnlockStep s = unlockChain.step();
  if (s == OsUnlockStep::Voice || s == OsUnlockStep::Accepted || (includeRecovery && s == OsUnlockStep::Recovery)) {
    unlockChain.abort();
    ux_nav_pop_to(1);
  }
}
