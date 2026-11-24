// Access LED state machine: what a controller/reader fault does to a tap.
#include <cassert>
#include <cstdio>
#include "../status_leds.h"

using arbor::AccessState;
using arbor::LedOutput;
using arbor::StatusLeds;

bool is(LedOutput out, bool red, bool yellow, bool green) {
  return out.red == red && out.yellow == yellow && out.green == green;
}

void identifyTests() {
  // Pattern: red, yellow, green chase (150 ms each), off, all three on, off.
  StatusLeds leds;
  leds.identify(1000);
  assert(leds.identifying(1000));
  assert(is(leds.tick(1000, false), true, false, false));
  assert(is(leds.tick(1149, false), true, false, false));
  assert(is(leds.tick(1150, false), false, true, false));
  assert(is(leds.tick(1300, false), false, false, true));
  assert(is(leds.tick(1450, false), false, false, false));
  assert(is(leds.tick(1600, false), true, true, true));
  assert(is(leds.tick(1799, false), true, true, true));
  assert(is(leds.tick(1800, false), false, false, false));
  assert(is(leds.tick(2000, false), true, false, false));  // Repeats every second.
  assert(leds.state() == AccessState::Locked);
  // Lasts 10 s, then the normal display comes back on its own.
  assert(is(leds.tick(1000 + 9600, false), true, true, true));
  assert(leds.identifying(1000 + 9999));
  assert(is(leds.tick(1000 + 10000, false), true, false, false));
  assert(!leds.identifying(1000 + 10000));
  assert(is(leds.tick(1000 + 10600, false), true, false, false));

  // It overlays a fault display, which returns afterwards; the fault itself is
  // still tracked and nothing about access changes.
  leds.identify(20000);
  assert(is(leds.tick(20600, true), true, true, true));
  assert(leds.state() == AccessState::Locked);
  const LedOutput fault = leds.tick(30000, true);
  assert(!fault.red && !fault.green && fault.yellow);

  // A badge tap cancels identify: the waiting blink and the result show as normal.
  leds.identify(40000);
  leds.beginScan(7, 40500);
  assert(!leds.identifying(40500));
  assert(is(leds.tick(40600, false), true, false, false));   // Checking blink, on phase.
  assert(is(leds.tick(41100, false), false, false, false));  // Checking blink, off phase.
  assert(leds.decide(7, true, 41200, 2000));
  assert(is(leds.tick(41800, false), false, false, true));   // Green, not the chase.
  assert(is(leds.tick(43300, false), true, false, false));   // Locked, no identify resumes.

  // Identify arriving while a tap waits never hides the tap or its result;
  // the remaining time shows once the reader is idle again.
  leds.beginScan(8, 50000);
  leds.identify(50100);
  assert(leds.state() == AccessState::Checking);
  assert(is(leds.tick(50600, false), false, false, false));  // Checking off phase, not the chase.
  assert(leds.decide(8, false, 50700));
  assert(leds.tick(50750, false).red && !leds.tick(50750, false).yellow);  // Denied flash.
  assert(is(leds.tick(52700, false), true, true, true));     // Idle again: 2600 ms into identify.
  assert(is(leds.tick(60100, false), true, false, false));   // Ended at 10 s.

  // A repeated identify restarts the 10 s window.
  leds.identify(70000);
  leds.identify(75000);
  assert(leds.identifying(84999));
  assert(!leds.identifying(85000));
  puts("PASS identify: chase/all-on pattern for 10 s, then normal; never hides a tap or result; a tap cancels it");
}

int main() {
  // A short fault while a tap is waiting keeps the tap; the decision that
  // arrives after the controller recovers is applied.
  StatusLeds leds;
  leds.beginScan(1, 0);
  assert(leds.tick(100, false).red);
  auto out = leds.tick(1200, true);  // Heartbeat late: yellow, still pending.
  assert(!out.red && !out.green && leds.state() == AccessState::Checking);
  leds.tick(2400, false);
  assert(leds.state() == AccessState::Checking);
  assert(leds.decide(1, true, 2500, 2000));
  assert(leds.tick(2600, false).green);

  // A fault while green is showing revokes it at once.
  out = leds.tick(2700, true);
  assert(!out.green && leds.state() == AccessState::Locked);
  assert(!leds.tick(2800, false).green);

  // A denial being shown is also cleared by a fault.
  leds.beginScan(2, 10000);
  assert(leds.decide(2, false, 10100));
  leds.tick(10200, true);
  assert(leds.state() == AccessState::Locked);

  // A fault that outlasts the decision timeout ends the tap; a late decision
  // is refused.
  leds.beginScan(3, 20000);
  leds.tick(21000, true);
  assert(leds.state() == AccessState::Checking);
  leds.tick(25000, true);
  assert(leds.state() == AccessState::Locked);
  assert(!leds.decide(3, true, 25100, 2000));

  // Without any fault, an unanswered tap still times out to "issue".
  leds.beginScan(4, 30000);
  leds.tick(35000, false);
  assert(leds.state() == AccessState::Issue);
  assert(!leds.decide(4, true, 35100, 2000));

  // Decisions for another scan are never applied.
  leds.beginScan(5, 40000);
  assert(!leds.decide(4, true, 40100, 2000));
  assert(leds.state() == AccessState::Checking);

  identifyTests();
  puts("PASS access LEDs: a pending tap survives a short fault; shown results are revoked; timeouts and scan binding hold");
}
