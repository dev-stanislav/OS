// Manifests, signatures and package files.
#include "internal.h"

#include <archive/archive.h>
#include <base/system.h>
#include <tls/tls.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <unordered_map>

namespace pkg {

using base::Json;

bool validId(std::string_view id)
{
    if (id.empty() || id.size() > 64 || id == "db") return false;
    for (char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'))
            return false;
    auto word = [](char c) { return c != '-' && c != '_' && c != '.'; };
    return word(id.front()) && word(id.back()) && id.find("..") == std::string_view::npos;
}

static bool hexBytes(const std::string& text, uint8_t* out, size_t size)
{
    if (text.size() != 2 * size) return false;
    for (size_t i = 0; i < text.size(); i++) {
        char c = text[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        out[i / 2] = static_cast<uint8_t>(i % 2 ? out[i / 2] | v : v << 4);
    }
    return true;
}

static bool commandName(const std::string& name)
{
    if (name.empty() || name.size() > 64 || name[0] == '.' || name[0] == '-') return false;
    return std::all_of(name.begin(), name.end(), [](unsigned char c) {
        return (c | 32) >= 'a' ? (c | 32) <= 'z' || c == '_' : (c >= '0' && c <= '9') || (c && strchr("+-._", c));
    });
}

// Text shown to people: one line or paragraphs, no control characters.
static bool plainText(const std::string& text, size_t limit, bool lines)
{
    if (text.size() > limit || !base::utf8Valid(text)) return false;
    return std::all_of(text.begin(), text.end(), [&](char c) {
        return static_cast<unsigned char>(c) >= 0x20 ? c != 0x7F : lines && c == '\n';
    });
}

static std::string translated(const Json& j, const char* key, const char* many)
{
    const std::string& local = j[many][base::language()].asString();
    return local.empty() ? j[key].asString() : local;
}

bool parseManifest(const Json& j, bool withFiles, Manifest* m, std::string* error)
{
    *m = Manifest();
    if (!j.isObject() || (withFiles && j["format"].asInt() != 2)) return set(error, "unknown package format");
    m->json = j;
    m->id = j["id"].asString();
    if (!validId(m->id)) return set(error, "invalid package id");
    m->name = translated(j, "name", "names");
    m->summary = translated(j, "summary", "summaries");
    m->description = translated(j, "description", "descriptions");
    m->version = j["version"].asString();
    m->type = j["type"].asString();
    m->architecture = j["architecture"].asString("any");
    m->minimumSystem = j["minimumSystem"].asString("0");
    m->developer = j["developer"].asString();
    m->licence = j["licence"].asString();
    m->category = j["category"].asString();
    m->homepage = j["homepage"].asString();
    if (m->name.empty() || !plainText(m->name, 100, false) || !plainText(m->summary, 300, false) ||
        !plainText(m->description, 20000, true) || !plainText(m->developer, 200, false) ||
        !plainText(m->licence, 100, false) || !plainText(m->category, 40, false) ||
        !plainText(m->homepage, 500, false))
        return set(error, m->id + ": invalid name or description");
    Version system;
    if (!Version::parse(m->version, &m->parsedVersion)) return set(error, m->id + ": invalid version");
    if (!Version::parse(m->minimumSystem, &system))
        return set(error, m->id + ": invalid minimum system version");
    if (m->type != "app" && m->type != "tool" && m->type != "data")
        return set(error, m->id + ": unknown package type");
    if (m->architecture != "any" && m->architecture != "i686" && m->architecture != "x86_64")
        return set(error, m->id + ": unknown architecture");
    if (j.has("dependencies") && !j["dependencies"].isObject())
        return set(error, m->id + ": invalid dependencies");
    for (const auto& [id, range] : j["dependencies"].members()) {
        Dependency d;
        d.id = id;
        if (!validId(id) || !range.isString() || !Range::parse(range.asString(), &d.range))
            return set(error, m->id + ": invalid dependency " + id);
        if (id == m->id) return set(error, m->id + ": depends on itself");
        if (std::any_of(m->dependencies.begin(), m->dependencies.end(),
                        [&](const Dependency& other) { return other.id == id; }))
            return set(error, m->id + ": dependency " + id + " appears twice");
        m->dependencies.push_back(std::move(d));
    }
    m->installedSize = static_cast<uint64_t>(std::max<int64_t>(j["installedSize"].asInt(), 0));

    std::unordered_map<std::string, uint32_t> modes;    // by path
    if (withFiles) {
        std::unordered_map<std::string, bool> folders;
        if (j["files"].items().empty()) return set(error, m->id + ": has no files");
        m->installedSize = 0;
        for (const Json& f : j["files"].items()) {
            PackageFile file;
            std::string clean;
            uint8_t hash[32];
            file.path = f["path"].asString();
            file.sha256 = f["sha256"].asString();
            int64_t size = f["size"].asInt(-1);
            const std::string& mode = f["mode"].asString();
            if (!archive::safeName(file.path, &clean) || clean != file.path)
                return set(error, m->id + ": invalid file name");
            if (size < 0 || size > INT64_MAX / 2 || !hexBytes(file.sha256, hash, 32) ||
                (mode != "0644" && mode != "0755"))
                return set(error, m->id + ": " + file.path + ": invalid entry");
            file.size = static_cast<uint64_t>(size);
            file.mode = mode == "0755" ? 0755 : 0644;
            if (!modes.emplace(file.path, file.mode).second)
                return set(error, m->id + ": " + file.path + " appears twice");
            for (size_t slash = clean.find('/'); slash != std::string::npos; slash = clean.find('/', slash + 1))
                folders.emplace(clean.substr(0, slash), true);
            if (m->installedSize > INT64_MAX / 2) return set(error, m->id + ": invalid size");
            m->installedSize += file.size;
            m->files.push_back(std::move(file));
        }
        for (const PackageFile& f : m->files)
            if (folders.count(f.path)) return set(error, m->id + ": " + f.path + " is a file and a folder");
        if (m->type == "app" && !modes.count("app.json"))
            return set(error, m->id + ": the application has no app.json");
    }
    if (j.has("commands") && !j["commands"].isObject()) return set(error, m->id + ": invalid commands");
    for (const auto& [name, path] : j["commands"].members()) {
        auto file = modes.find(path.asString());
        if (!commandName(name) || !path.isString() ||
            (withFiles && (file == modes.end() || file->second != 0755)))
            return set(error, m->id + ": invalid command " + name);
        m->commands.push_back({name, path.asString()});
    }
    return true;
}

std::string installPath(const Manifest& m)
{
    return m.type == "app" ? "/Applications/" + m.id + ".miniapp" : std::string(kRoot) + "/" + m.id;
}

const char* trustText(Trust trust)
{
    switch (trust) {
    case Trust::Trusted: return "signed";
    case Trust::Unsigned: return "unsigned";
    case Trust::UnknownKey: return "signed with an unknown key";
    default: return "wrong signature";
    }
}

std::vector<Key> trustedKeys()
{
    std::vector<Key> keys;
    std::vector<base::DirEntry> entries;
    std::string directory = base::rootPath(kKeys);
    base::listDir(directory, &entries);
    for (const base::DirEntry& e : entries) {
        std::string text;
        Json j;
        Key key;
        if (base::pathExtension(e.name) != "json" ||
            !base::readFile(e.path(directory), &text, 64 << 10) || !Json::parse(text, &j))
            continue;
        key.id = j["id"].asString();
        key.name = j["name"].asString();
        if (key.id.empty() || !hexBytes(j["publicKey"].asString(), key.publicKey, 65) ||
            key.publicKey[0] != 4) {
            base::logError("%s: invalid key", e.path(directory).c_str());
            continue;
        }
        keys.push_back(key);
    }
    return keys;
}

Trust checkSignature(std::string_view data, const std::string& signature, Key* signer)
{
    Json j;
    uint8_t raw[64], hash[32];
    if (!Json::parse(signature, &j) || j["algorithm"].asString() != "ecdsa-p256-sha256" ||
        !hexBytes(j["signature"].asString(), raw, 64))
        return Trust::BadSignature;
    for (const Key& key : trustedKeys()) {
        if (key.id != j["keyId"].asString()) continue;
        tls_sha256(data.data(), data.size(), hash);
        if (!tls_verify_p256(key.publicKey, hash, raw)) return Trust::BadSignature;
        if (signer) *signer = key;
        return Trust::Trusted;
    }
    return Trust::UnknownKey;
}

bool openPackage(const std::string& path, Package* out, std::string* error)
{
    *out = Package();
    out->path = path;
    archive::Limits limits;
    limits.maxRatio = 1000;             // the manifest states every size
    out->reader = archive::Reader::open(path, error, limits);
    if (!out->reader) return false;
    archive::Reader& zip = *out->reader;
    int manifest = zip.find("META/manifest.json"), signature = zip.find("META/signature.json");
    if (zip.format() != archive::Format::Zip || manifest < 0)
        return set(error, path + ": not a MiniOS package");
    std::string text, signatureText;
    Json j;
    if (!zip.read(static_cast<size_t>(manifest), &text, kMaxManifest, error)) return false;
    // The signature is checked before the document is looked at.
    if (signature >= 0) {
        Key key;
        if (!zip.read(static_cast<size_t>(signature), &signatureText, 64 << 10, error)) return false;
        out->trust = checkSignature(text, signatureText, &key);
        out->keyName = key.name;
    }
    std::string why;
    if (!Json::parse(text, &j, &why) || !parseManifest(j, true, &out->manifest, &why))
        return set(error, path + ": damaged manifest: " + why);

    // The archive holds exactly what the manifest lists.
    std::unordered_map<std::string, const PackageFile*> listed;
    for (const PackageFile& f : out->manifest.files) listed["Payload/" + f.path] = &f;
    std::unordered_map<std::string, bool> seen;
    for (const archive::Entry& e : zip.entries()) {
        if (e.type == archive::Entry::Directory) continue;
        if (!seen.emplace(e.name, true).second) return set(error, path + ": " + e.name + " appears twice");
        if (e.name == "META/manifest.json" || e.name == "META/signature.json") continue;
        auto f = listed.find(e.name);
        if (e.type != archive::Entry::File || f == listed.end())
            return set(error, path + ": " + e.name + " is not listed in the manifest");
        if (f->second->size != e.size) return set(error, path + ": " + e.name + " has a wrong size");
        listed.erase(f);
    }
    if (!listed.empty()) return set(error, path + ": " + listed.begin()->first + " is missing");
    return true;
}

bool verifyPackage(const Package& package, std::string* error)
{
    std::string data;
    for (const PackageFile& f : package.manifest.files) {
        int i = package.reader->find("Payload/" + f.path);
        uint8_t hash[32];
        if (i < 0 || !package.reader->read(static_cast<size_t>(i), &data, SIZE_MAX, error)) return false;
        tls_sha256(data.data(), data.size(), hash);
        if (base::hex(hash, 32) != f.sha256)
            return set(error, package.path + ": " + f.path + " was modified");
    }
    return true;
}

static std::string release(const char* key)
{
    std::string text;
    base::readFile(base::rootPath("/System/Config/system-release"), &text, 64 << 10);
    for (const std::string& line : base::split(text, '\n')) {
        size_t equals = line.find('=');
        if (equals == std::string::npos || line.substr(0, equals) != key) continue;
        std::string value = base::trim(line.substr(equals + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
            value = value.substr(1, value.size() - 2);
        return value;
    }
    return "";
}
std::string systemVersion()
{
    std::string v = release("VERSION");
#ifdef MINIOS_VERSION
    if (v.empty()) v = MINIOS_VERSION;
#endif
    return v.empty() ? "0" : v;
}
std::string systemArchitecture()
{
    std::string a = release("ARCH");
    if (!a.empty()) return a;
    return sizeof(void*) == 8 ? "x86_64" : "i686";
}

}  // namespace pkg
