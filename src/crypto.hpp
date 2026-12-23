// crypto.hpp - Ed25519 signatures through the OpenSSL EVP library (the "standard crypto library")
#pragma once
#include "util.hpp"
#include "sha256.hpp"
#include <openssl/evp.h>

namespace cl {
struct KeyPair { std::string priv, pub; };   // both 32 bytes, hex encoded

inline KeyPair generateKeyPair() {
    KeyPair kp;
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
    EVP_PKEY* key = nullptr;
    if (!ctx || EVP_PKEY_keygen_init(ctx) <= 0 || EVP_PKEY_keygen(ctx, &key) <= 0) {
        if (ctx) EVP_PKEY_CTX_free(ctx);
        return kp;
    }
    uint8_t pr[32], pu[32];
    size_t l1 = 32, l2 = 32;
    EVP_PKEY_get_raw_private_key(key, pr, &l1);
    EVP_PKEY_get_raw_public_key(key, pu, &l2);
    EVP_PKEY_free(key);
    EVP_PKEY_CTX_free(ctx);
    kp.priv = toHex(pr, 32);
    kp.pub = toHex(pu, 32);
    return kp;
}

inline std::string signMessage(const std::string& privHex, const std::string& msg) {
    std::vector<uint8_t> pr;
    if (!fromHex(privHex, pr) || pr.size() != 32) return "";
    EVP_PKEY* key = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, pr.data(), 32);
    if (!key) return "";
    EVP_MD_CTX* md = EVP_MD_CTX_new();
    uint8_t sig[64];
    size_t sl = 64;
    bool ok = md && EVP_DigestSignInit(md, nullptr, nullptr, nullptr, key) == 1 &&
              EVP_DigestSign(md, sig, &sl, (const uint8_t*)msg.data(), msg.size()) == 1;
    if (md) EVP_MD_CTX_free(md);
    EVP_PKEY_free(key);
    return ok ? toHex(sig, sl) : "";
}

// Thread-safe: every call builds its own key and context objects.
inline bool verifyMessage(const std::string& pubHex, const std::string& msg, const std::string& sigHex) {
    std::vector<uint8_t> pu, sg;
    if (!fromHex(pubHex, pu) || pu.size() != 32 || !fromHex(sigHex, sg) || sg.size() != 64) return false;
    EVP_PKEY* key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, pu.data(), 32);
    if (!key) return false;
    EVP_MD_CTX* md = EVP_MD_CTX_new();
    bool ok = md && EVP_DigestVerifyInit(md, nullptr, nullptr, nullptr, key) == 1 &&
              EVP_DigestVerify(md, sg.data(), 64, (const uint8_t*)msg.data(), msg.size()) == 1;
    if (md) EVP_MD_CTX_free(md);
    EVP_PKEY_free(key);
    return ok;
}

// Wallet address = "CL" + first 20 bytes of SHA-256(public key), hex encoded (42 characters).
inline std::string addressOfPub(const std::string& pubHex) {
    std::vector<uint8_t> pu;
    if (!fromHex(pubHex, pu)) return "";
    uint8_t d[32];
    sha256(pu.data(), pu.size(), d);
    return "CL" + toHex(d, 20);
}

inline bool isAddress(const std::string& a) {
    return a.size() == 42 && a[0] == 'C' && a[1] == 'L' && isHex(a.substr(2), 40);
}
} // namespace cl
