#include "client/phi_sync_proto.h"
#include <cassert>
int main() {
  phi_client::sync::SettingValue value;
  value.SetBool(true);
  assert(value.Serialize() == std::string("\x10\x01", 2));
}
