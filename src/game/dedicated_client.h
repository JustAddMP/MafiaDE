#pragma once
#include "net/session.h"

namespace mc::game::DedicatedClient {

void Install();
void Attach(net::Session& session);
void Reset();  // end or connection loss; a reconnect requires a fresh hello
std::string Model();  // session-only override, empty for the player's saved choice
std::string Notice(float width, float px);

}  // namespace mc::game::DedicatedClient
