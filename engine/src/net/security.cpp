// engine/src/net/security.cpp
// Handshake v2: per-account HMAC proofs, an Ed25519 server identity, X25519
// ephemeral keys and ChaCha20-Poly1305 records (M6-01).
#include "net/security.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>

namespace ge::net
{
namespace
{

using Cipher = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using KeyContext = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;
using DigestContext = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;

Secret mac(const Secret& key, std::span<const std::uint8_t> bytes)
{
    Secret result{};
    unsigned length = 0;
    if (HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), bytes.data(), bytes.size(),
             result.data(), &length) == nullptr ||
        length != 32) {
        throw std::runtime_error("HMAC failed");
    }
    return result;
}

Secret ephemeralKey(Secret& privateBytes)
{
    KeyContext context(EVP_PKEY_CTX_new_id(EVP_PKEY_X25519, nullptr), EVP_PKEY_CTX_free);
    EVP_PKEY* raw = nullptr;
    if (!context || EVP_PKEY_keygen_init(context.get()) != 1 ||
        EVP_PKEY_keygen(context.get(), &raw) != 1) {
        throw std::runtime_error("X25519 key generation failed");
    }
    Key key(raw, EVP_PKEY_free);
    Secret publicBytes{};
    std::size_t publicSize = 32;
    std::size_t privateSize = 32;
    if (EVP_PKEY_get_raw_public_key(key.get(), publicBytes.data(), &publicSize) != 1 ||
        publicSize != 32 ||
        EVP_PKEY_get_raw_private_key(key.get(), privateBytes.data(), &privateSize) != 1 ||
        privateSize != 32) {
        throw std::runtime_error("X25519 key export failed");
    }
    return publicBytes;
}

std::array<std::uint8_t, 64> sign(const Secret& seed, std::span<const std::uint8_t> message)
{
    Key key(EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed.data(), seed.size()),
            EVP_PKEY_free);
    DigestContext ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    std::array<std::uint8_t, 64> signature{};
    std::size_t length = signature.size();
    if (!key || !ctx || EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) != 1 ||
        EVP_DigestSign(ctx.get(), signature.data(), &length, message.data(), message.size()) != 1 ||
        length != 64) {
        throw std::runtime_error("Ed25519 signing failed");
    }
    return signature;
}

bool verify(const Secret& publicKey, std::span<const std::uint8_t> message,
            std::span<const std::uint8_t> signature)
{
    Key key(
        EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, publicKey.data(), publicKey.size()),
        EVP_PKEY_free);
    DigestContext ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    return key && ctx &&
           EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1 &&
           EVP_DigestVerify(ctx.get(), signature.data(), signature.size(), message.data(),
                            message.size()) == 1;
}

void putU32(Bytes& b, std::uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i) {
        b.push_back(static_cast<std::uint8_t>(v >> (i * 8u)));
    }
}

std::uint32_t getU32(std::span<const std::uint8_t> b, std::size_t at)
{
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i) {
        v |= static_cast<std::uint32_t>(b[at + i]) << (i * 8u);
    }
    return v;
}

} // namespace

Secret randomSecret()
{
    Secret key{};
    if (RAND_bytes(key.data(), static_cast<int>(key.size())) != 1) {
        throw std::runtime_error("CSPRNG failed");
    }
    return key;
}

Secret secretFromHex(std::string_view hex)
{
    if (hex.size() != 64) {
        throw std::invalid_argument("a key must be 64 hex characters");
    }
    Secret key{};
    const auto digit = [](char c) -> unsigned {
        if (c >= '0' && c <= '9') {
            return static_cast<unsigned>(c - '0');
        }
        if (c >= 'a' && c <= 'f') {
            return static_cast<unsigned>(c - 'a' + 10);
        }
        if (c >= 'A' && c <= 'F') {
            return static_cast<unsigned>(c - 'A' + 10);
        }
        throw std::invalid_argument("invalid hex key");
    };
    for (std::size_t i = 0; i < key.size(); ++i) {
        key[i] = static_cast<std::uint8_t>((digit(hex[2 * i]) << 4u) | digit(hex[2 * i + 1]));
    }
    return key;
}

std::string secretToHex(const Secret& key)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    for (auto byte : key) {
        hex += digits[static_cast<unsigned>(byte) >> 4u];
        hex += digits[static_cast<unsigned>(byte) & 15u];
    }
    return hex;
}

bool isZero(const Secret& key) noexcept
{
    return std::all_of(key.begin(), key.end(), [](std::uint8_t b) { return b == 0; });
}

ServerIdentity ServerIdentity::generate()
{
    return fromSeed(randomSecret());
}

ServerIdentity ServerIdentity::fromSeed(const Secret& seed)
{
    ServerIdentity id;
    id.seed = seed;
    Key key(EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed.data(), seed.size()),
            EVP_PKEY_free);
    std::size_t length = id.publicKey.size();
    if (!key || EVP_PKEY_get_raw_public_key(key.get(), id.publicKey.data(), &length) != 1 ||
        length != 32) {
        throw std::runtime_error("Ed25519 key derivation failed");
    }
    return id;
}

bool ServerIdentity::valid() const noexcept
{
    return !isZero(seed) && !isZero(publicKey);
}

AccountDirectory AccountDirectory::parse(std::string_view text)
{
    AccountDirectory d;
    std::size_t start = 0;
    unsigned line = 0;
    while (start <= text.size()) {
        ++line;
        const std::size_t end = text.find('\n', start);
        std::string_view row =
            text.substr(start, end == std::string_view::npos ? text.size() - start : end - start);
        start = end == std::string_view::npos ? text.size() + 1 : end + 1;
        while (!row.empty() && (row.back() == '\r' || row.back() == ' ' || row.back() == '\t')) {
            row.remove_suffix(1);
        }
        while (!row.empty() && (row.front() == ' ' || row.front() == '\t')) {
            row.remove_prefix(1);
        }
        if (row.empty() || row.front() == '#') {
            continue;
        }
        const std::size_t space = row.find_first_of(" \t");
        if (space == std::string_view::npos) {
            throw std::invalid_argument("accounts line " + std::to_string(line) +
                                        ": expected '<account> <key>'");
        }
        std::uint32_t account = 0;
        const auto id = row.substr(0, space);
        const auto parsed = std::from_chars(id.data(), id.data() + id.size(), account);
        std::string_view key = row.substr(space + 1);
        while (!key.empty() && (key.front() == ' ' || key.front() == '\t')) {
            key.remove_prefix(1);
        }
        if (parsed.ec != std::errc{} || parsed.ptr != id.data() + id.size() || account == 0) {
            throw std::invalid_argument("accounts line " + std::to_string(line) +
                                        ": invalid account id");
        }
        const Secret secret = secretFromHex(key);
        if (isZero(secret) || d.find(account) != nullptr) {
            throw std::invalid_argument("accounts line " + std::to_string(line) +
                                        ": zero key or duplicate account");
        }
        d.add(account, secret);
    }
    return d;
}

void AccountDirectory::add(std::uint32_t account, const Secret& key)
{
    if (account == 0 || isZero(key)) {
        throw std::invalid_argument("invalid account");
    }
    m_keys[account] = key;
}

const Secret* AccountDirectory::find(std::uint32_t account) const noexcept
{
    const auto it = m_keys.find(account);
    return it == m_keys.end() ? nullptr : &it->second;
}

SecureSession::SecureSession(const ClientCredentials& credentials, double created)
    : m_role(Role::Client), m_pin(credentials.serverKey), m_account(credentials.account),
      m_key(credentials.key), m_created(created)
{
    if (!std::isfinite(created) || credentials.account == 0 || isZero(credentials.key)) {
        throw std::invalid_argument("client credentials need an account id and a key");
    }
}

SecureSession::SecureSession(const AccountDirectory& accounts, const ServerIdentity& identity,
                             double created)
    : m_role(Role::Server), m_accounts(&accounts), m_server(&identity), m_created(created)
{
    if (!std::isfinite(created) || !identity.valid()) {
        throw std::invalid_argument("server session needs a valid identity");
    }
}

SecureSession::~SecureSession()
{
    OPENSSL_cleanse(m_key.data(), m_key.size());
    OPENSSL_cleanse(m_tx.data(), m_tx.size());
    OPENSSL_cleanse(m_rx.data(), m_rx.size());
    OPENSSL_cleanse(m_ephemeral.data(), m_ephemeral.size());
}

Bytes SecureSession::transcript(std::uint8_t purpose) const
{
    Bytes t{'G', 'E', '6', 2, purpose};
    putU32(t, m_account);
    t.insert(t.end(), m_client.begin(), m_client.end());
    t.insert(t.end(), m_challenge.begin(), m_challenge.end());
    t.insert(t.end(), m_identity.begin(), m_identity.end());
    return t;
}

Bytes SecureSession::hello()
{
    if (m_role != Role::Client || m_state != 0) {
        return {};
    }
    m_client = ephemeralKey(m_ephemeral);
    m_state = 1;
    Bytes out{1};
    putU32(out, m_account);
    out.insert(out.end(), m_client.begin(), m_client.end());
    return out;
}

bool SecureSession::derive()
{
    const Secret& peer = m_role == Role::Client ? m_challenge : m_client;
    Key own(EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, m_ephemeral.data(),
                                         m_ephemeral.size()),
            EVP_PKEY_free);
    Key remote(EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, peer.data(), peer.size()),
               EVP_PKEY_free);
    KeyContext context(own ? EVP_PKEY_CTX_new(own.get(), nullptr) : nullptr, EVP_PKEY_CTX_free);
    Secret shared{};
    std::size_t length = shared.size();
    // OpenSSL refuses an all-zero result, which is what a low-order peer
    // point produces.
    if (!context || !remote || EVP_PKEY_derive_init(context.get()) != 1 ||
        EVP_PKEY_derive_set_peer(context.get(), remote.get()) != 1 ||
        EVP_PKEY_derive(context.get(), shared.data(), &length) != 1 || length != 32 ||
        isZero(shared)) {
        OPENSSL_cleanse(shared.data(), shared.size());
        return false;
    }
    // The account key is mixed in, so traffic keys bind the authenticated
    // account as well as the ephemeral exchange.
    Bytes material(shared.begin(), shared.end());
    material.insert(material.end(), m_key.begin(), m_key.end());
    const Secret prk = mac(m_key, material);
    const Secret clientTx = mac(prk, transcript(4));
    const Secret serverTx = mac(prk, transcript(5));
    OPENSSL_cleanse(shared.data(), shared.size());
    OPENSSL_cleanse(material.data(), material.size());
    OPENSSL_cleanse(m_ephemeral.data(), m_ephemeral.size());
    m_tx = m_role == Role::Client ? clientTx : serverTx;
    m_rx = m_role == Role::Client ? serverTx : clientTx;
    m_state = 3;
    return true;
}

bool SecureSession::expired(double now) const noexcept
{
    return !std::isfinite(now) || now < m_created || (!established() && now - m_created > 5.0);
}

bool SecureSession::established() const noexcept
{
    return m_state == 3;
}

std::optional<Bytes> SecureSession::handshake(std::span<const std::uint8_t> packet, double now)
{
    if (expired(now) || established() || packet.empty()) {
        return std::nullopt;
    }
    if (m_role == Role::Server && m_state == 0 && packet.size() == kHelloBytes && packet[0] == 1) {
        m_account = getU32(packet, 1);
        std::copy_n(packet.begin() + 5, 32, m_client.begin());
        const Secret* key = m_account != 0 ? m_accounts->find(m_account) : nullptr;
        if (key != nullptr) {
            m_key = *key;
        } else {
            // An unknown account gets a decoy proof indistinguishable from a
            // real one, so the handshake does not enumerate accounts; the
            // final step then fails.
            Bytes label{'d', 'e', 'c', 'o', 'y'};
            putU32(label, m_account);
            m_key = mac(m_server->seed, label);
            m_unknownAccount = true;
        }
        m_challenge = ephemeralKey(m_ephemeral);
        m_identity = m_server->publicKey;
        const Bytes signed2 = transcript(2);
        const auto signature = sign(m_server->seed, signed2);
        const Secret proof = mac(m_key, signed2);
        Bytes reply{2};
        reply.insert(reply.end(), m_challenge.begin(), m_challenge.end());
        reply.insert(reply.end(), m_identity.begin(), m_identity.end());
        reply.insert(reply.end(), signature.begin(), signature.end());
        reply.insert(reply.end(), proof.begin(), proof.end());
        m_state = 2;
        return reply;
    }
    if (m_role == Role::Client && m_state == 1 && packet.size() == kChallengeBytes &&
        packet[0] == 2) {
        std::copy_n(packet.begin() + 1, 32, m_challenge.begin());
        std::copy_n(packet.begin() + 33, 32, m_identity.begin());
        if (m_pin && CRYPTO_memcmp(m_pin->data(), m_identity.data(), 32) != 0) {
            return std::nullopt;
        }
        const Bytes signed2 = transcript(2);
        if (!verify(m_identity, signed2, packet.subspan(65, 64))) {
            return std::nullopt;
        }
        const Secret proof = mac(m_key, signed2);
        if (CRYPTO_memcmp(proof.data(), packet.data() + 129, 32) != 0) {
            return std::nullopt;
        }
        const Secret response = mac(m_key, transcript(3));
        Bytes reply{3};
        reply.insert(reply.end(), response.begin(), response.end());
        if (!derive()) {
            return std::nullopt;
        }
        return reply;
    }
    if (m_role == Role::Server && m_state == 2 && packet.size() == kProofBytes && packet[0] == 3) {
        const Secret proof = mac(m_key, transcript(3));
        if (m_unknownAccount || CRYPTO_memcmp(proof.data(), packet.data() + 1, 32) != 0) {
            return std::nullopt;
        }
        if (!derive()) {
            return std::nullopt;
        }
        return Bytes{};
    }
    return std::nullopt;
}

Bytes SecureSession::seal(Channel channel, std::span<const std::uint8_t> plain)
{
    const auto c = static_cast<std::size_t>(channel);
    if (!established() || c >= 2 || plain.empty() ||
        plain.size() > maxPacketBytes - kSealOverhead ||
        m_sent[c] == std::numeric_limits<std::uint64_t>::max()) {
        return {};
    }
    Bytes packet(9 + plain.size() + 16);
    packet[0] = 4;
    const std::uint64_t seq = ++m_sent[c];
    std::array<std::uint8_t, 12> nonce{};
    nonce[0] = static_cast<std::uint8_t>(channel);
    for (unsigned i = 0; i < 8; ++i) {
        packet[1 + i] = static_cast<std::uint8_t>(seq >> (8 * i));
        nonce[4 + i] = packet[1 + i];
    }
    Cipher context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    int count = 0;
    int tail = 0;
    if (!context ||
        EVP_EncryptInit_ex(context.get(), EVP_chacha20_poly1305(), nullptr, m_tx.data(),
                           nonce.data()) != 1 ||
        EVP_EncryptUpdate(context.get(), nullptr, &count, packet.data(), 9) != 1 ||
        EVP_EncryptUpdate(context.get(), packet.data() + 9, &count, plain.data(),
                          static_cast<int>(plain.size())) != 1 ||
        EVP_EncryptFinal_ex(context.get(), packet.data() + 9 + count, &tail) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_AEAD_GET_TAG, 16,
                            packet.data() + packet.size() - 16) != 1) {
        throw std::runtime_error("AEAD encryption failed");
    }
    return packet;
}

std::optional<Bytes> SecureSession::open(Channel channel, std::span<const std::uint8_t> packet)
{
    const auto c = static_cast<std::size_t>(channel);
    if (!established() || c >= 2 || packet.size() < kSealOverhead + 1 ||
        packet.size() > maxPacketBytes || packet[0] != 4) {
        return std::nullopt;
    }
    std::uint64_t seq = 0;
    std::array<std::uint8_t, 12> nonce{};
    nonce[0] = static_cast<std::uint8_t>(channel);
    for (unsigned i = 0; i < 8; ++i) {
        seq |= static_cast<std::uint64_t>(packet[1 + i]) << (8 * i);
        nonce[4 + i] = packet[1 + i];
    }
    if (seq == 0 || (seq <= m_high[c] && (m_high[c] - seq >= 64 ||
                                          (m_seen[c] & (std::uint64_t{1} << (m_high[c] - seq)))))) {
        return std::nullopt;
    }
    Bytes plain(packet.size() - kSealOverhead);
    Cipher context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    int count = 0;
    int tail = 0;
    std::array<std::uint8_t, 16> tag{};
    std::copy_n(packet.end() - 16, 16, tag.begin());
    if (!context ||
        EVP_DecryptInit_ex(context.get(), EVP_chacha20_poly1305(), nullptr, m_rx.data(),
                           nonce.data()) != 1 ||
        EVP_DecryptUpdate(context.get(), nullptr, &count, packet.data(), 9) != 1 ||
        EVP_DecryptUpdate(context.get(), plain.data(), &count, packet.data() + 9,
                          static_cast<int>(plain.size())) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_AEAD_SET_TAG, 16, tag.data()) != 1 ||
        EVP_DecryptFinal_ex(context.get(), plain.data() + count, &tail) != 1) {
        return std::nullopt;
    }
    // The replay window moves only after authentication succeeded.
    if (seq > m_high[c]) {
        const std::uint64_t shift = seq - m_high[c];
        m_seen[c] = shift >= 64 ? 1u : (m_seen[c] << shift) | 1u;
        m_high[c] = seq;
    } else {
        m_seen[c] |= std::uint64_t{1} << (m_high[c] - seq);
    }
    return plain;
}

} // namespace ge::net
