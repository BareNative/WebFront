// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — components/update
// Role: Verifies the ECDSA P-256 / SHA-256 signature of a file with the cryptography of the operating system.
// Thread: worker-safe | Alloc: unrestricted
// LLM: never implement cryptography here: OpenSSL, CNG and Security.framework do it; only encodings are parsed

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
// clang-format off: bcrypt.h needs the types of windows.h
    #include <windows.h>
    #include <bcrypt.h>
// clang-format on
#elif defined(__APPLE__)
    #include <CommonCrypto/CommonDigest.h>
    #include <CoreFoundation/CoreFoundation.h>
    #include <Security/Security.h>
#else
    #include <openssl/evp.h>
    #include <openssl/x509.h>
#endif

namespace webfront::update {

enum class Errc {
    invalidKey,        ///< the public key is not an ECDSA P-256 key
    invalidSignature,  ///< the signature does not match the file and the key
    pending,           ///< a previous update is neither confirmed nor rolled back
    io,                ///< a file could not be read, written or renamed
    crypto             ///< the operating system's cryptography failed
};

class UpdateError : public std::runtime_error {
public:
    UpdateError(Errc errorCode, const std::string& what) : std::runtime_error(what), errc(errorCode) { }
    [[nodiscard]] Errc code() const noexcept {
        return errc;
    }

private:
    Errc errc;
};

namespace detail {

// The DER prefix of a SubjectPublicKeyInfo that holds an uncompressed point of the curve prime256v1; the point follows.
inline constexpr std::array<std::uint8_t, 26> p256KeyPrefix{0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01,
                                                            0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07, 0x03, 0x42, 0x00};

[[nodiscard]] inline std::optional<std::vector<std::uint8_t>> decodeBase64(std::string_view text) {
    std::vector<std::uint8_t> bytes;
    std::uint32_t             buffer  = 0;
    int                       bits    = 0;
    bool                      padding = false;
    for (const char c : text) {
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t')
            continue;
        if (c == '=') {
            padding = true;
            continue;
        }
        std::uint32_t value = 0;
        if (c >= 'A' && c <= 'Z')
            value = static_cast<std::uint32_t>(c - 'A');
        else if (c >= 'a' && c <= 'z')
            value = static_cast<std::uint32_t>(c - 'a' + 26);
        else if (c >= '0' && c <= '9')
            value = static_cast<std::uint32_t>(c - '0' + 52);
        else if (c == '+')
            value = 62;
        else if (c == '/')
            value = 63;
        else
            return std::nullopt;
        if (padding)
            return std::nullopt;
        buffer = ((buffer << 6) | value) & 0xFFFFFF;
        bits  += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes.push_back(static_cast<std::uint8_t>(buffer >> bits));
        }
    }
    return bytes;
}

/// The r||s form (32 bytes each) of a DER ECDSA signature of P-256, or nothing when the encoding is not strict DER.
[[nodiscard]] inline std::optional<std::array<std::uint8_t, 64>> rawSignature(std::span<const std::byte> der) {
    const auto at = [&](std::size_t i) {
        return static_cast<std::uint8_t>(der[i]);
    };
    if (der.size() < 8 || der.size() > 72 || at(0) != 0x30 || at(1) != der.size() - 2)
        return std::nullopt;
    std::array<std::uint8_t, 64> raw{};
    std::size_t                  position = 2;
    for (std::size_t part = 0; part < 2; ++part) {
        if (position + 2 > der.size() || at(position) != 0x02)
            return std::nullopt;
        std::size_t length = at(position + 1);
        position          += 2;
        if (length == 0 || length > 33 || position + length > der.size() || (at(position) & 0x80) != 0)
            return std::nullopt;
        if (at(position) == 0 && length > 1) {
            if ((at(position + 1) & 0x80) == 0)
                return std::nullopt;  // a superfluous leading zero
            ++position;
            --length;
        }
        if (length > 32)
            return std::nullopt;
        for (std::size_t i = 0; i < length; ++i)
            raw[part * 32 + 32 - length + i] = at(position + i);
        position += length;
    }
    if (position != der.size())
        return std::nullopt;
    return raw;
}

/// Feeds the file to `update` in blocks.
template <typename Update>
void readBlocks(const std::filesystem::path& file, Update&& update) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream)
        throw UpdateError(Errc::io, "cannot read " + file.string());
    std::vector<char> block(std::size_t{1} << 16);
    while (stream) {
        stream.read(block.data(), static_cast<std::streamsize>(block.size()));
        if (const auto count = stream.gcount(); count > 0)
            update(block.data(), static_cast<std::size_t>(count));
    }
    if (stream.bad())
        throw UpdateError(Errc::io, "cannot read " + file.string());
}

}  // namespace detail

/// An ECDSA P-256 public key: the application's own, embedded in the application.
class PublicKey {
public:
    /// From the PEM text that `openssl ec -in key.pem -pubout` writes.
    [[nodiscard]] static PublicKey fromPem(std::string_view pem) {
        constexpr std::string_view begin = "-----BEGIN PUBLIC KEY-----", end = "-----END PUBLIC KEY-----";
        const auto                 first = pem.find(begin);
        const auto                 last  = pem.find(end);
        if (first == std::string_view::npos || last == std::string_view::npos || last < first + begin.size())
            throw UpdateError(Errc::invalidKey, "not a PEM public key");
        const auto der = detail::decodeBase64(pem.substr(first + begin.size(), last - first - begin.size()));
        if (!der || der->size() != detail::p256KeyPrefix.size() + 65 || !std::equal(detail::p256KeyPrefix.begin(), detail::p256KeyPrefix.end(), der->begin())
            || (*der)[detail::p256KeyPrefix.size()] != 0x04)
            throw UpdateError(Errc::invalidKey, "not an ECDSA P-256 public key (prime256v1, uncompressed)");
        PublicKey key;
        std::copy(der->begin() + detail::p256KeyPrefix.size(), der->end(), key.bytes.begin());
        return key;
    }

    /// The uncompressed point, 0x04 followed by X and Y.
    [[nodiscard]] const std::array<std::uint8_t, 65>& point() const noexcept {
        return bytes;
    }

private:
    PublicKey() = default;
    std::array<std::uint8_t, 65> bytes{};
};

/// True when `signature`, a DER ECDSA signature (`openssl dgst -sha256 -sign key.pem -out app.sig app`), is that of the
/// content of `file` for `key`. Throws UpdateError when the file cannot be read or the system's cryptography fails.
[[nodiscard]] inline bool verifySignature(const std::filesystem::path& file, std::span<const std::byte> signature, const PublicKey& key) {
    const auto raw = detail::rawSignature(signature);
    if (!raw)
        return false;
#if defined(_WIN32)
    struct Algorithm {
        BCRYPT_ALG_HANDLE handle{};
        explicit Algorithm(LPCWSTR name) {
            if (BCryptOpenAlgorithmProvider(&handle, name, nullptr, 0) != 0)
                throw UpdateError(Errc::crypto, "CNG provider unavailable");
        }
        ~Algorithm() {
            BCryptCloseAlgorithmProvider(handle, 0);
        }
        Algorithm(const Algorithm&)            = delete;
        Algorithm& operator=(const Algorithm&) = delete;
    };
    Algorithm          sha{BCRYPT_SHA256_ALGORITHM};
    Algorithm          ecdsa{BCRYPT_ECDSA_P256_ALGORITHM};
    BCRYPT_HASH_HANDLE hash{};
    if (BCryptCreateHash(sha.handle, &hash, nullptr, 0, nullptr, 0, 0) != 0)
        throw UpdateError(Errc::crypto, "CNG hash unavailable");
    const std::unique_ptr<void, decltype(&BCryptDestroyHash)> hashOwner{hash, &BCryptDestroyHash};
    detail::readBlocks(file, [&](char* data, std::size_t size) {
        if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(data), static_cast<ULONG>(size), 0) != 0)
            throw UpdateError(Errc::crypto, "CNG hashing failed");
    });
    std::array<UCHAR, 32> digest{};
    if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) != 0)
        throw UpdateError(Errc::crypto, "CNG hashing failed");
    std::array<UCHAR, sizeof(BCRYPT_ECCKEY_BLOB) + 64> blob{};
    const BCRYPT_ECCKEY_BLOB                           header{BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32};
    std::copy_n(reinterpret_cast<const UCHAR*>(&header), sizeof(header), blob.begin());
    std::copy(key.point().begin() + 1, key.point().end(), blob.begin() + sizeof(header));
    BCRYPT_KEY_HANDLE publicKey{};
    if (BCryptImportKeyPair(ecdsa.handle, nullptr, BCRYPT_ECCPUBLIC_BLOB, &publicKey, blob.data(), static_cast<ULONG>(blob.size()), 0) != 0)
        throw UpdateError(Errc::invalidKey, "the point of the public key is not on the curve");
    const std::unique_ptr<void, decltype(&BCryptDestroyKey)> keyOwner{publicKey, &BCryptDestroyKey};
    auto                                                     copy = *raw;
    return BCryptVerifySignature(publicKey, nullptr, digest.data(), static_cast<ULONG>(digest.size()), copy.data(), static_cast<ULONG>(copy.size()), 0) == 0;
#elif defined(__APPLE__)
    using Owner     = std::unique_ptr<const void, decltype(&CFRelease)>;
    const auto data = [](const void* bytes, std::size_t size) {
        auto* value = CFDataCreate(nullptr, static_cast<const UInt8*>(bytes), static_cast<CFIndex>(size));
        if (!value)
            throw UpdateError(Errc::crypto, "CFData allocation failed");
        return value;
    };
    CC_SHA256_CTX context;
    CC_SHA256_Init(&context);
    detail::readBlocks(file, [&](char* block, std::size_t size) {
        CC_SHA256_Update(&context, block, static_cast<CC_LONG>(size));
    });
    std::array<unsigned char, CC_SHA256_DIGEST_LENGTH> digest{};
    CC_SHA256_Final(digest.data(), &context);
    const int   bits = 256;
    const Owner size{CFNumberCreate(nullptr, kCFNumberIntType, &bits), &CFRelease};
    const void* names[]  = {kSecAttrKeyType, kSecAttrKeyClass, kSecAttrKeySizeInBits};
    const void* values[] = {kSecAttrKeyTypeECSECPrimeRandom, kSecAttrKeyClassPublic, size.get()};
    const Owner attributes{CFDictionaryCreate(nullptr, names, values, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks), &CFRelease};
    const Owner point{data(key.point().data(), key.point().size()), &CFRelease};
    const auto  publicKey = SecKeyCreateWithData(static_cast<CFDataRef>(point.get()), static_cast<CFDictionaryRef>(attributes.get()), nullptr);
    if (!publicKey)
        throw UpdateError(Errc::invalidKey, "the point of the public key is not on the curve");
    const Owner keyOwner{publicKey, &CFRelease};
    const Owner digestData{data(digest.data(), digest.size()), &CFRelease};
    const Owner signatureData{data(signature.data(), signature.size()), &CFRelease};
    return SecKeyVerifySignature(publicKey,
                                 kSecKeyAlgorithmECDSASignatureDigestX962SHA256,
                                 static_cast<CFDataRef>(digestData.get()),
                                 static_cast<CFDataRef>(signatureData.get()),
                                 nullptr);
#else
    std::vector<unsigned char> der(detail::p256KeyPrefix.begin(), detail::p256KeyPrefix.end());
    der.insert(der.end(), key.point().begin(), key.point().end());
    const unsigned char*                                      cursor = der.data();
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> publicKey{d2i_PUBKEY(nullptr, &cursor, static_cast<long>(der.size())), &EVP_PKEY_free};
    if (!publicKey)
        throw UpdateError(Errc::invalidKey, "the point of the public key is not on the curve");
    const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context{EVP_MD_CTX_new(), &EVP_MD_CTX_free};
    if (!context || EVP_DigestVerifyInit(context.get(), nullptr, EVP_sha256(), nullptr, publicKey.get()) != 1)
        throw UpdateError(Errc::crypto, "OpenSSL cannot verify ECDSA P-256");
    detail::readBlocks(file, [&](char* block, std::size_t size) {
        if (EVP_DigestVerifyUpdate(context.get(), block, size) != 1)
            throw UpdateError(Errc::crypto, "OpenSSL hashing failed");
    });
    return EVP_DigestVerifyFinal(context.get(), reinterpret_cast<const unsigned char*>(signature.data()), signature.size()) == 1;
#endif
}

}  // namespace webfront::update
