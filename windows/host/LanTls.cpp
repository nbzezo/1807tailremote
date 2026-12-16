#include "LanTls.h"
#include "SettingsStore.h"
#include <windows.h>
#define SECURITY_WIN32
#include <security.h>
#include <schannel.h>
#include <ncrypt.h>
#include <wincrypt.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace tv::lan {
namespace {
bool sendAll(SOCKET s, const char* data, size_t size) {
    while (size) {
        int n = send(s, data, static_cast<int>(std::min<size_t>(size, 65536)), 0);
        if (n <= 0) return false;
        data += n; size -= n;
    }
    return true;
}
}
struct TlsIdentity::State {
    HCRYPTPROV provider = 0;
    HCRYPTKEY key = 0;
    std::wstring keyName;
    bool persistent = false;
    PCCERT_CONTEXT certificate = nullptr;
    CredHandle credentials{};
    bool ready = false;
    ~State() {
        if (ready) FreeCredentialsHandle(&credentials);
        if (certificate) CertFreeCertificateContext(certificate);
        if (key) CryptDestroyKey(key);
        if (provider) CryptReleaseContext(provider, 0);
        if (!persistent && !keyName.empty()) {
            HCRYPTPROV deleted = 0;
            CryptAcquireContextW(&deleted, keyName.c_str(), MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET | CRYPT_SILENT);
        }
    }
};
TlsIdentity::TlsIdentity(std::string installationId, std::function<std::string()> loadCertificate,
                         std::function<bool(const std::string&)> saveCertificate) : state_(std::make_unique<State>()) {
    auto& s = *state_;
    BYTE random[16];
    if (BCryptGenRandom(nullptr, random, sizeof(random), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != ERROR_SUCCESS) return;
    std::wstring keyName = L"TailRemote-LAN-";
    constexpr wchar_t hex[] = L"0123456789abcdef";
    for (BYTE b : random) { keyName += hex[b >> 4]; keyName += hex[b & 15]; }
    if (installationId.size() == 32 && installationId.find_first_not_of("0123456789abcdef") == std::string::npos) {
        keyName = L"TailRemote-LAN-" + std::wstring(installationId.begin(), installationId.end()); s.persistent = true;
    }
    if (!CryptAcquireContextW(&s.provider, keyName.c_str(), MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_SILENT) &&
        !CryptAcquireContextW(&s.provider, keyName.c_str(), MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET | CRYPT_SILENT)) return;
    s.keyName = keyName;
    if (!CryptGetUserKey(s.provider, AT_KEYEXCHANGE, &s.key) && !CryptGenKey(s.provider, CALG_RSA_KEYX, 2048u << 16, &s.key)) return;
    DWORD size = 0;
    if (!CertStrToNameW(X509_ASN_ENCODING, L"CN=TailRemote LAN", CERT_X500_NAME_STR, nullptr, nullptr, &size, nullptr)) return;
    std::vector<BYTE> name(size);
    if (!CertStrToNameW(X509_ASN_ENCODING, L"CN=TailRemote LAN", CERT_X500_NAME_STR, nullptr, name.data(), &size, nullptr)) return;
    CERT_NAME_BLOB subject{size, name.data()};
    CRYPT_ALGORITHM_IDENTIFIER algorithm{const_cast<char*>(szOID_RSA_SHA256RSA), {}};
    SYSTEMTIME start{}, end{};
    GetSystemTime(&start); end = start; ++end.wYear;
    // Clamp leap day to a valid date in the following year.
    if (end.wMonth == 2 && end.wDay == 29) end.wDay = 28;
    CRYPT_KEY_PROV_INFO keyInfo{};
    keyInfo.pwszContainerName = keyName.data();
    keyInfo.pwszProvName = const_cast<wchar_t*>(MS_ENH_RSA_AES_PROV_W);
    keyInfo.dwKeySpec = AT_KEYEXCHANGE;
    keyInfo.dwProvType = PROV_RSA_AES;
    if (s.persistent) {
        auto saved = loadCertificate ? loadCertificate() : settings::read().root().str("lanTlsCertificate"); DWORD derSize = 0;
        if (saved.size() <= 32768 && !saved.empty() && CryptStringToBinaryA(saved.data(), static_cast<DWORD>(saved.size()), CRYPT_STRING_BASE64,
            nullptr, &derSize, nullptr, nullptr)) {
            std::vector<BYTE> der(derSize);
            if (CryptStringToBinaryA(saved.data(), static_cast<DWORD>(saved.size()), CRYPT_STRING_BASE64, der.data(), &derSize, nullptr, nullptr))
                s.certificate = CertCreateCertificateContext(X509_ASN_ENCODING, der.data(), derSize);
        }
        if (s.certificate) {
            CertSetCertificateContextProperty(s.certificate, CERT_KEY_PROV_INFO_PROP_ID, 0, &keyInfo);
            HCRYPTPROV_OR_NCRYPT_KEY_HANDLE handle = 0; DWORD spec = 0; BOOL free = FALSE;
            bool valid = CertVerifyTimeValidity(nullptr, s.certificate->pCertInfo) == 0 &&
                CryptAcquireCertificatePrivateKey(s.certificate, CRYPT_ACQUIRE_COMPARE_KEY_FLAG | CRYPT_ACQUIRE_SILENT_FLAG, nullptr, &handle, &spec, &free);
            if (handle && free) CryptReleaseContext(handle, 0);
            if (!valid) { CertFreeCertificateContext(s.certificate); s.certificate = nullptr; }
        }
    }
    if (!s.certificate) {
        s.certificate = CertCreateSelfSignCertificate(s.provider, &subject, 0, &keyInfo, &algorithm, &start, &end, nullptr);
        if (s.certificate && s.persistent) {
            DWORD encodedSize = 0;
            if (!CryptBinaryToStringA(s.certificate->pbCertEncoded, s.certificate->cbCertEncoded, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                nullptr, &encodedSize)) return;
            std::string encoded(encodedSize, '\0');
            if (!CryptBinaryToStringA(s.certificate->pbCertEncoded, s.certificate->cbCertEncoded, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                encoded.data(), &encodedSize)) return;
            if (!encoded.empty() && encoded.back() == '\0') encoded.pop_back();
            if (saveCertificate ? !saveCertificate(encoded) : !settings::update([&](MutJsonVal root) { root.set("lanTlsCertificate", encoded); })) return;
        }
    }
    if (!s.certificate) return;
    SCHANNEL_CRED config{};
    config.dwVersion = SCHANNEL_CRED_VERSION;
    config.cCreds = 1; config.paCred = &s.certificate;
    config.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
    config.dwFlags = 0;
    TimeStamp expiry{};
    auto status = AcquireCredentialsHandleW(nullptr, const_cast<wchar_t*>(UNISP_NAME_W), SECPKG_CRED_INBOUND,
        nullptr, &config, nullptr, nullptr, &s.credentials, &expiry);
    s.ready = status == SEC_E_OK;
}
TlsIdentity::~TlsIdentity() = default;
bool TlsIdentity::valid() const { return state_->ready; }
std::string TlsIdentity::fingerprint() const {
    if (!state_->certificate) return {};
    BYTE hash[32]; DWORD size = sizeof(hash);
    if (!CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr,
        state_->certificate->pbCertEncoded, state_->certificate->cbCertEncoded, hash, &size)) return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (BYTE b : hash) { result += hex[b >> 4]; result += hex[b & 15]; }
    return result;
}
struct TlsConnection::State {
    SOCKET socket;
    TlsIdentity::State* identity = nullptr;
    CredHandle clientCredentials{};
    bool clientCredentialsReady = false;
    std::wstring host;
    std::string expectedFingerprint, peerFingerprint;
    bool identityMismatch = false;
    CtxtHandle context{};
    bool contextCreated = false, ready = false;
    SecPkgContext_StreamSizes sizes{};
    std::vector<char> cipher, plain;
    size_t plainOffset = 0;
    ~State() {
        if (contextCreated) DeleteSecurityContext(&context);
        if (clientCredentialsReady) FreeCredentialsHandle(&clientCredentials);
    }
    bool receive() {
        // A TLS record is at most 2^14 + 2048 bytes. Allow a bounded handshake flight.
        if (cipher.size() >= 256 * 1024) return false;
        char buffer[16384];
        int n = recv(socket, buffer, sizeof(buffer), 0);
        if (n <= 0) return false;
        cipher.insert(cipher.end(), buffer, buffer + n);
        return true;
    }
    void retainExtra(const SecBuffer* buffers, size_t count) {
        size_t extra = 0;
        for (size_t i = 0; i < count; ++i)
            if (buffers[i].BufferType == SECBUFFER_EXTRA) extra = buffers[i].cbBuffer;
        if (extra <= cipher.size() && extra) cipher.erase(cipher.begin(), cipher.end() - extra);
        else cipher.clear();
    }
};
TlsConnection::TlsConnection(SOCKET socket, TlsIdentity& identity) : state_(std::make_unique<State>()) {
    state_->socket = socket; state_->identity = identity.state_.get();
}
TlsConnection::~TlsConnection() = default;
TlsConnection::TlsConnection(SOCKET socket, std::wstring host, std::string expectedFingerprint) : state_(std::make_unique<State>()) {
    auto& s = *state_; s.socket = socket; s.host = std::move(host); s.expectedFingerprint = std::move(expectedFingerprint);
    SCHANNEL_CRED config{}; config.dwVersion = SCHANNEL_CRED_VERSION;
    config.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
    config.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO;
    TimeStamp expiry{};
    s.clientCredentialsReady = AcquireCredentialsHandleW(nullptr, const_cast<wchar_t*>(UNISP_NAME_W), SECPKG_CRED_OUTBOUND,
        nullptr, &config, nullptr, nullptr, &s.clientCredentials, &expiry) == SEC_E_OK;
}
std::string TlsConnection::peerFingerprint() const { return state_->peerFingerprint; }
bool TlsConnection::identityMismatch() const { return state_->identityMismatch; }
bool TlsConnection::clientHandshake() {
    auto& s = *state_;
    if (!s.clientCredentialsReady || (!s.expectedFingerprint.empty() && s.expectedFingerprint.size() != 64)) return false;
    for (unsigned rounds = 0; rounds < 64; ++rounds) {
        SecBuffer in[2]{{static_cast<ULONG>(s.cipher.size()), SECBUFFER_TOKEN, s.cipher.data()}, {0, SECBUFFER_EMPTY, nullptr}};
        SecBuffer out{0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc input{SECBUFFER_VERSION, 2, in}, output{SECBUFFER_VERSION, 1, &out};
        ULONG attributes = 0; TimeStamp expiry{};
        auto status = InitializeSecurityContextW(&s.clientCredentials, s.contextCreated ? &s.context : nullptr,
            s.host.data(), ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
            ISC_REQ_EXTENDED_ERROR | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM,
            0, SECURITY_NATIVE_DREP, s.contextCreated ? &input : nullptr, 0, &s.context, &output, &attributes, &expiry);
        if (status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED) s.contextCreated = true;
        bool sent = true;
        if (out.pvBuffer) {
            if (out.cbBuffer) sent = sendAll(s.socket, static_cast<char*>(out.pvBuffer), out.cbBuffer);
            FreeContextBuffer(out.pvBuffer);
        }
        if (!sent) return false;
        if (status == SEC_E_INCOMPLETE_MESSAGE) { if (!s.receive()) return false; continue; }
        if (status != SEC_E_OK && status != SEC_I_CONTINUE_NEEDED) return false;
        s.retainExtra(in, 2);
        if (status == SEC_E_OK) {
            PCCERT_CONTEXT certificate = nullptr;
            if (QueryContextAttributesW(&s.context, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &certificate) != SEC_E_OK) return false;
            BYTE hash[32]; DWORD size = sizeof(hash);
            bool hashed = CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr, certificate->pbCertEncoded,
                certificate->cbCertEncoded, hash, &size) != FALSE;
            CertFreeCertificateContext(certificate);
            if (!hashed) return false;
            constexpr char hex[] = "0123456789abcdef";
            for (BYTE b : hash) { s.peerFingerprint += hex[b >> 4]; s.peerFingerprint += hex[b & 15]; }
            if (!s.expectedFingerprint.empty()) {
                unsigned char difference = 0;
                for (size_t i = 0; i < 64; ++i) difference |= s.peerFingerprint[i] ^ s.expectedFingerprint[i];
                if (difference) { s.identityMismatch = true; return false; }
            }
            s.ready = QueryContextAttributesW(&s.context, SECPKG_ATTR_STREAM_SIZES, &s.sizes) == SEC_E_OK;
            return s.ready;
        }
        if (s.cipher.empty() && !s.receive()) return false;
    }
    return false;
}
bool TlsConnection::handshake() {
    auto& s = *state_;
    if (!s.identity) return clientHandshake();
    if (!s.identity->ready) return false;
    for (unsigned rounds = 0; rounds < 64; ++rounds) {
        if (s.cipher.empty() && !s.receive()) return false;
        SecBuffer in[2]{{static_cast<ULONG>(s.cipher.size()), SECBUFFER_TOKEN, s.cipher.data()}, {0, SECBUFFER_EMPTY, nullptr}};
        SecBuffer out{0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc input{SECBUFFER_VERSION, 2, in}, output{SECBUFFER_VERSION, 1, &out};
        ULONG attributes = 0; TimeStamp expiry{};
        auto status = AcceptSecurityContext(&s.identity->credentials, s.contextCreated ? &s.context : nullptr,
            &input, ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_CONFIDENTIALITY |
            ASC_REQ_EXTENDED_ERROR | ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM,
            SECURITY_NATIVE_DREP, &s.context, &output, &attributes, &expiry);
        if (status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED) s.contextCreated = true;
        bool sent = true;
        if (out.pvBuffer) {
            if (out.cbBuffer) sent = sendAll(s.socket, static_cast<char*>(out.pvBuffer), out.cbBuffer);
            FreeContextBuffer(out.pvBuffer);
        }
        if (!sent) return false;
        if (status == SEC_E_INCOMPLETE_MESSAGE) { if (!s.receive()) return false; continue; }
        if (status != SEC_E_OK && status != SEC_I_CONTINUE_NEEDED) return false;
        s.retainExtra(in, 2);
        if (status == SEC_E_OK) {
            s.ready = QueryContextAttributesW(&s.context, SECPKG_ATTR_STREAM_SIZES, &s.sizes) == SEC_E_OK;
            return s.ready;
        }
    }
    return false;
}
int TlsConnection::read(char* data, int capacity) {
    auto& s = *state_;
    if (!s.ready || capacity <= 0) return -1;
    while (s.plainOffset == s.plain.size()) {
        s.plain.clear(); s.plainOffset = 0;
        if (s.cipher.empty() && !s.receive()) return 0;
        SecBuffer buffers[4]{{static_cast<ULONG>(s.cipher.size()), SECBUFFER_DATA, s.cipher.data()},
            {0, SECBUFFER_EMPTY, nullptr}, {0, SECBUFFER_EMPTY, nullptr}, {0, SECBUFFER_EMPTY, nullptr}};
        SecBufferDesc input{SECBUFFER_VERSION, 4, buffers};
        auto status = DecryptMessage(&s.context, &input, 0, nullptr);
        if (status == SEC_E_INCOMPLETE_MESSAGE) { if (!s.receive()) return -1; continue; }
        if (status == SEC_I_CONTEXT_EXPIRED) return 0;
        if (status != SEC_E_OK) return -1;
        for (const auto& buffer : buffers) if (buffer.BufferType == SECBUFFER_DATA && buffer.cbBuffer) {
            const char* p = static_cast<const char*>(buffer.pvBuffer);
            s.plain.insert(s.plain.end(), p, p + buffer.cbBuffer);
        }
        s.retainExtra(buffers, 4);
    }
    size_t count = std::min<size_t>(capacity, s.plain.size() - s.plainOffset);
    std::memcpy(data, s.plain.data() + s.plainOffset, count); s.plainOffset += count;
    return static_cast<int>(count);
}
int TlsConnection::write(const char* data, int size) {
    auto& s = *state_;
    if (!s.ready || size <= 0) return -1;
    ULONG count = std::min<ULONG>(size, s.sizes.cbMaximumMessage);
    std::vector<char> record(s.sizes.cbHeader + count + s.sizes.cbTrailer);
    std::memcpy(record.data() + s.sizes.cbHeader, data, count);
    SecBuffer buffers[4]{{s.sizes.cbHeader, SECBUFFER_STREAM_HEADER, record.data()},
        {count, SECBUFFER_DATA, record.data() + s.sizes.cbHeader},
        {s.sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, record.data() + s.sizes.cbHeader + count},
        {0, SECBUFFER_EMPTY, nullptr}};
    SecBufferDesc output{SECBUFFER_VERSION, 4, buffers};
    if (EncryptMessage(&s.context, 0, &output, 0) != SEC_E_OK) return -1;
    for (const auto& buffer : buffers) if (buffer.cbBuffer &&
        !sendAll(s.socket, static_cast<const char*>(buffer.pvBuffer), buffer.cbBuffer)) return -1;
    return count;
}
}
