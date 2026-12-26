// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_AUTH_TRANSPORT_H_
#define PHI_DATA_CORE_AUTH_TRANSPORT_H_
#include "client/phi_data_core_signed_in.h"
namespace phi_client {
class PhiAuth;
namespace data_core {
// Capture one authenticated subject and its tenant origin. The browser must
// join this account's worker before destroying PhiAuth or switching tenants.
// Tokens stay in the host; a token for another subject is never forwarded.
SignedInEffects::Http MakeAuthenticatedCoreHttp(PhiAuth& auth,std::string subject);
}
}
#endif
