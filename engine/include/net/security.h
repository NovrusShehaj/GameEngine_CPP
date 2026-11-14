// engine/include/net/security.h
// Authenticated, encrypted sessions over ENet (M6-01), handshake version 2.
//
// Identity is per account: every player holds its own 256-bit key, which the
// server looks up by account id, so one player's key cannot authenticate as
// another player. The server additionally proves an Ed25519 identity by
// signing the handshake transcript; a client that pins the server's public
// key cannot be talked to by anyone holding only account keys (or a stolen
// account database). Fresh X25519 keys on both sides give every session
// distinct traffic keys, erased after derivation, so a recording plus a later
// key compromise does not decrypt past sessions.
//
// Messages (byte 0 is the type):
//   1 hello      account u32 | client X25519 public (32)
//   2 challenge  server X25519 public (32) | server identity (32)
//                | Ed25519 signature (64) | HMAC(account key, transcript) (32)
//   3 proof      HMAC(account key, transcript') (32)
//   4 sealed     sequence u64 | ChaCha20-Poly1305 ciphertext | tag (16)
#pragma once

#include "net/transport.h"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace ge::net
{

using Secret = std::array<std::uint8_t, 32>;
Secret randomSecret();
// 64 hex characters; throws std::invalid_argument otherwise.
Secret secretFromHex(std::string_view hex);
std::string secretToHex(const Secret& key);
bool isZero(const Secret& key) noexcept;

// The server's long-term signing identity.
struct ServerIdentity {
    Secret seed{};      // Ed25519 private seed
    Secret publicKey{}; // Ed25519 public key, what clients pin

    static ServerIdentity generate();
    static ServerIdentity fromSeed(const Secret& seed);
    bool valid() const noexcept;
};

// Account id -> key. Parsed from text lines "<account> <64 hex>", '#' comments.
class AccountDirectory
{
public:
    // Throws std::invalid_argument on a malformed line, a duplicate or zero
    // account id, or an all-zero key.
    static AccountDirectory parse(std::string_view text);
    void add(std::uint32_t account, const Secret& key);
    const Secret* find(std::uint32_t account) const noexcept;
    std::size_t size() const noexcept
    {
        return m_keys.size();
    }

private:
    std::map<std::uint32_t, Secret> m_keys;
};

struct ClientCredentials {
    std::uint32_t account = 0;
    Secret key{};
    // When set, the server must prove exactly this identity.
    std::optional<Secret> serverKey;
};

class SecureSession
{
public:
    enum class Role { Client, Server };
    // Client session.
    SecureSession(const ClientCredentials& credentials, double createdAt);
    // Server session. Both references must outlive the session.
    SecureSession(const AccountDirectory& accounts, const ServerIdentity& identity,
                  double createdAt);
    ~SecureSession();
    SecureSession(const SecureSession&) = delete;
    SecureSession& operator=(const SecureSession&) = delete;
    SecureSession(SecureSession&&) = delete;
    SecureSession& operator=(SecureSession&&) = delete;

    Bytes hello();
    // Consumes one handshake message; returns the reply (empty when the
    // handshake completed without one) or nullopt on any failure.
    std::optional<Bytes> handshake(std::span<const std::uint8_t> packet, double now);
    bool established() const noexcept;
    bool expired(double now) const noexcept;
    // The authenticated account (server side, after establishment).
    std::uint32_t account() const noexcept
    {
        return m_account;
    }
    // The identity the server proved (client side, after establishment).
    const Secret& serverIdentity() const noexcept
    {
        return m_identity;
    }

    Bytes seal(Channel channel, std::span<const std::uint8_t> plain);
    std::optional<Bytes> open(Channel channel, std::span<const std::uint8_t> packet);

    static constexpr std::size_t kHelloBytes = 37;
    static constexpr std::size_t kChallengeBytes = 161;
    static constexpr std::size_t kProofBytes = 33;
    static constexpr std::size_t kSealOverhead = 25;

private:
    Bytes transcript(std::uint8_t purpose) const;
    bool derive();

    Role m_role;
    const AccountDirectory* m_accounts = nullptr;
    const ServerIdentity* m_server = nullptr;
    std::optional<Secret> m_pin;
    std::uint32_t m_account = 0;
    Secret m_key{};
    Secret m_client{}, m_challenge{}, m_identity{}, m_tx{}, m_rx{}, m_ephemeral{};
    double m_created;
    unsigned m_state = 0;
    bool m_unknownAccount = false;
    std::array<std::uint64_t, 2> m_sent{}, m_high{}, m_seen{};
};

} // namespace ge::net
