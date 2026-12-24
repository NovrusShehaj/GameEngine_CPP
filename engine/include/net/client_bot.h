// engine/include/net/client_bot.h
// A bot that plays through a NetworkClient (M6-09): it sees only the client's
// predicted pawn and the remote pawns the server chose to send, and acts
// only through commands and RPCs, like a person at a keyboard.
#pragma once

#include "gameplay/fps_bot.h"
#include "net/session.h"

#include <cstdint>

namespace ge::net
{

gameplay::BotPerception perceiveFromClient(const NetworkClient& client, double now);

class ClientBot
{
public:
    explicit ClientBot(std::uint32_t seed) : m_brain(seed) {}
    // Sends every command that is due, plus buys at the start of buy time.
    // Returns the number of commands sent.
    unsigned update(NetworkClient& client, double now);

private:
    gameplay::BotBrain m_brain;
    std::int32_t m_boughtRound = -1;
};

} // namespace ge::net
