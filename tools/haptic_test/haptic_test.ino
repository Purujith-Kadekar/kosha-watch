/*
 * haptic_test.ino — check the vibration motor on the Waveshare ESP32-S3-Touch-AMOLED-2.06
 *
 * The schematic shows a motor driven from GPIO18 through a transistor. Nothing in Waveshare's pin
 * table mentions it, so this sketch confirms it really vibrates and finds the right polarity and
 * strength before the haptic feedback is built into the watch UI.
 *
 *   Board: ESP32S3 Dev Module, USB CDC On Boot: Enabled, Serial Monitor 115200 + "Newline".
 *   Type a number and press Enter:
 *     1 tick   2 click   3 double click   4 buzz   5 strength sweep (30% .. 100%)   6 toggle polarity
 * If you feel nothing on any test, type 6 and try again, then tell me what happened.
 */
static const int MOTOR_PIN = 18;
static bool activeHigh = true;

static void motor(bool on) { digitalWrite(MOTOR_PIN, (on == activeHigh) ? HIGH : LOW); }

// ~2 kHz software PWM for `ms` milliseconds at `duty` percent (enough to compare strengths)
static void pulse(int ms, int duty) {
  uint32_t end = millis() + ms;
  const int period = 500, on = period * duty / 100;
  while ((int32_t)(end - millis()) > 0) {
    if (on > 0) { motor(true);  delayMicroseconds(on); }
    if (on < period) { motor(false); delayMicroseconds(period - on); }
  }
  motor(false);
}

static void run(int test) {
  switch (test) {
    case 1: Serial.println("tick");         pulse(10, 100); break;
    case 2: Serial.println("click");        pulse(25, 100); break;
    case 3: Serial.println("double click"); pulse(20, 100); delay(70); pulse(20, 100); break;
    case 4: Serial.println("buzz");         pulse(250, 100); break;
    case 5:
      for (int d = 30; d <= 100; d += 35) { Serial.printf("strength %d%%\n", d); pulse(120, d); delay(450); }
      break;
    case 6: activeHigh = !activeHigh; Serial.printf("polarity: %s\n", activeHigh ? "HIGH = motor on" : "LOW = motor on"); break;
    default: Serial.println("1 tick  2 click  3 double  4 buzz  5 strength  6 toggle polarity");
  }
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);
  pinMode(MOTOR_PIN, OUTPUT);
  motor(false);
  Serial.println("\n=== Haptic motor test (GPIO18) ===");
  run(0);
}

void loop() {
  if (Serial.available()) {
    int c = Serial.read();
    if (c >= '0' && c <= '9') run(c - '0');
  }
}
