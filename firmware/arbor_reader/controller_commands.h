#pragma once

#include <stdint.h>
#include <string.h>

namespace arbor {

// Signed maintenance commands the gateway may send to
// POST /api/controller/command, alongside controller_status and
// access_decision. Advertised in the signed controller state as "commands".
// "maintenance" opens (minutes 1-30) or closes (0) the admin window in which
// the unauthenticated page may show tag details and write tags. "reset_nfc"
// runs the PN532 reset-pin self-test (see runPn532ResetTest).
enum class ControllerCommand { None, Identify, Restart, Maintenance, ResetNfc };

constexpr const char *kControllerCommandNames[] = {"identify", "restart", "maintenance", "reset_nfc"};

inline ControllerCommand parseControllerCommand(const char *type) {
  if (type == nullptr) return ControllerCommand::None;
  if (strcmp(type, "identify") == 0) return ControllerCommand::Identify;
  if (strcmp(type, "restart") == 0) return ControllerCommand::Restart;
  if (strcmp(type, "maintenance") == 0) return ControllerCommand::Maintenance;
  if (strcmp(type, "reset_nfc") == 0) return ControllerCommand::ResetNfc;
  return ControllerCommand::None;
}

// A restart is scheduled only after its ack has been handed to the socket,
// then runs kDelayMs later so the reply and the connection close reach the
// gateway first. A second request never pushes a pending restart later.
class DeferredRestart {
 public:
  static constexpr uint32_t kDelayMs = 300;

  void schedule(uint32_t now) {
    if (pending_) return;
    pending_ = true;
    at_ = now + kDelayMs;
  }

  bool pending() const { return pending_; }

  bool due(uint32_t now) const {
    return pending_ && static_cast<int32_t>(now - at_) >= 0;
  }

 private:
  bool pending_ = false;
  uint32_t at_ = 0;
};

}  // namespace arbor
