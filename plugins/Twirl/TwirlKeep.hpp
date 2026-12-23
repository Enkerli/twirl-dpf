/*
 * Keep, in the plugin: the take the page just kept goes where every suite
 * piece's takes go (docs/LIBRARY_SPEC.md §8 in mtilt-suite):
 *
 *   <Music>/MTILT/Takes/Twirl/<yyyy-mm-dd hh-mm-ss> Take N/   take.json, take.mid, flow.json
 *   the suite library's items/<id>.json                       the item that announces it
 *
 * In a browser, the page can't write there, so Keep hands over a .zip laid out
 * the same way; in the plugin it sends the files here instead, and the Take
 * Player finds the take without anything to unzip. Where those folders are is
 * SuiteLibrary.hpp's (suite/, a copy of mtilt-suite's
 * packages/library/native/SuiteLibrary.hpp; CI checks the two match), so a
 * library the musicker moved elsewhere is followed here too.
 *
 * The page sends setState("keep", text), text being lines:
 *   the take's folder name
 *   the item's id
 *   the item, as one line of JSON, with "@@TWIRL_FOLDER@@" where its folder goes
 *   then one line per file: "<name> <base64>"
 * and hears twirlKept({ ok, path?, item?, error? }).
 *
 * The page is web content, so what it may write is narrow: one new folder under
 * Takes/Twirl, plain file names in it (no folders, nothing hidden), and one new
 * item; nothing is ever replaced. On the page's thread, never the audio's.
 */

#ifndef TWIRL_KEEP_HPP_INCLUDED
#define TWIRL_KEEP_HPP_INCLUDED

#include "suite/SuiteLibrary.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <system_error>
#include <vector>

namespace twirl {
namespace keep {

namespace fs = std::filesystem;
namespace suitelib = enkerli::suitelib;

inline const char* folderMark() { return "@@TWIRL_FOLDER@@"; }

/** A folder name a take may have: printable, no separators, not hidden. */
inline bool plainFolderName(const std::string& n)
{
    if (n.empty() || n.size() > 160 || n[0] == '.' || n[0] == ' ')
        return false;
    for (const unsigned char c : n)
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            return false;
    return true;
}

/** A file the page may write in the take's folder: letters, digits, " ._-", not hidden. */
inline bool plainFileName(const std::string& n)
{
    if (n.empty() || n.size() > 120 || n[0] == '.')
        return false;
    for (const unsigned char c : n)
        if (! ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' || c == '_' || c == '-'))
            return false;
    return true;
}

inline bool base64Decode(const std::string& in, std::vector<uint8_t>& out)
{
    out.clear();
    uint32_t acc = 0;
    int bits = 0;
    for (const char ch : in)
    {
        int v;
        if (ch >= 'A' && ch <= 'Z') v = ch - 'A';
        else if (ch >= 'a' && ch <= 'z') v = ch - 'a' + 26;
        else if (ch >= '0' && ch <= '9') v = ch - '0' + 52;
        else if (ch == '+') v = 62;
        else if (ch == '/') v = 63;
        else if (ch == '=') break;
        else return false;
        acc = (acc << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((acc >> bits) & 0xff));
        }
    }
    return true;
}

inline std::string jsonString(const std::string& s)
{
    std::string o = "\"";
    for (const unsigned char c : s)
    {
        if (c == '"' || c == '\\') { o += '\\'; o += static_cast<char>(c); }
        else if (c < 0x20)
        {
            char b[8];
            std::snprintf(b, sizeof(b), "\\u%04x", c);
            o += b;
        }
        else o += static_cast<char>(c);
    }
    return o + "\"";
}

struct Result
{
    bool ok = false;
    std::string path, item, error;

    /** The JavaScript that tells the page. */
    std::string js() const
    {
        std::string o = std::string("window.twirlKept && twirlKept({ok:") + (ok ? "true" : "false");
        if (! path.empty()) o += ",path:" + jsonString(path);
        if (! item.empty()) o += ",item:" + jsonString(item);
        if (! error.empty()) o += ",error:" + jsonString(error);
        return o + "})";
    }
};

/** Write the take the page kept (the "keep" message's text). */
inline Result write(const std::string& text)
{
    Result r;
    std::vector<std::string> lines;
    for (size_t at = 0; at <= text.size();)
    {
        const size_t nl = text.find('\n', at);
        lines.push_back(text.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
        if (nl == std::string::npos) break;
        at = nl + 1;
    }
    if (lines.size() < 4) { r.error = "the take didn't arrive whole"; return r; }
    const std::string folder = lines[0], id = lines[1];
    std::string item = lines[2];
    if (! plainFolderName(folder)) { r.error = "not a folder name a take may have"; return r; }
    if (item.find("\"envelope\":\"enkerli-library-item\"") == std::string::npos || item.find(folderMark()) == std::string::npos)
    { r.error = "not a take's library item"; return r; }

    struct File { std::string name; std::vector<uint8_t> bytes; };
    std::vector<File> files;
    size_t total = 0;
    for (size_t i = 3; i < lines.size(); ++i)
    {
        if (lines[i].empty()) continue;
        const size_t sp = lines[i].rfind(' ');
        File f;
        f.name = sp == std::string::npos ? std::string() : lines[i].substr(0, sp);
        if (! plainFileName(f.name)) { r.error = "not a file name a take may have"; return r; }
        if (! base64Decode(lines[i].substr(sp + 1), f.bytes)) { r.error = "a file didn't arrive whole"; return r; }
        total += f.bytes.size();
        files.push_back(std::move(f));
    }
    if (files.empty()) { r.error = "nothing to keep"; return r; }
    if (total > 512u * 1024u * 1024u) { r.error = "too large to keep"; return r; }

    std::string safeId;
    for (const char c : id)
        safeId += ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') ? c : '-';
    if (safeId.empty()) { r.error = "the take's item has no id"; return r; }
    const std::string itemFile = safeId.substr(0, 90) + ".json";

    std::error_code ec;
    const fs::path root = suitelib::takesDir();
    if (root.empty()) { r.error = "there is no takes folder here"; return r; }
    const fs::path pieceDir = root / "Twirl";
    fs::create_directories(pieceDir, ec);
    fs::path dir = pieceDir / folder;
    for (int n = 2; fs::exists(dir, ec) && n < 100; ++n)
        dir = pieceDir / (folder + " " + std::to_string(n));
    if (! fs::create_directory(dir, ec)) { r.error = "couldn't make the take's folder in " + suitelib::folderForItem(pieceDir); return r; }
    for (const File& f : files)
    {
        FILE* const out = std::fopen((dir / f.name).string().c_str(), "wb");
        const bool wrote = out != nullptr && (f.bytes.empty() || std::fwrite(f.bytes.data(), 1, f.bytes.size(), out) == f.bytes.size());
        if (out == nullptr || std::fclose(out) != 0 || ! wrote)
        {
            fs::remove_all(dir, ec);   // nothing half kept
            r.error = "couldn't write " + f.name;
            return r;
        }
    }
    if (! suitelib::isTakeFolder(dir)) { fs::remove_all(dir, ec); r.error = "no take.json or take.mid among the files"; return r; }
    r.ok = true;
    r.path = suitelib::folderForItem(dir);

    // The item, pointing at the folder as it ended up (a second take in the same second gets " 2").
    const std::string mark = folderMark();
    const std::string quoted = jsonString(r.path);
    for (size_t at = item.find(mark); at != std::string::npos; at = item.find(mark, at + quoted.size() - 2))
        item.replace(at, mark.size(), quoted.substr(1, quoted.size() - 2));
    std::string why;
    if (suitelib::writeNewItem(itemFile, item, why))
        r.item = itemFile;
    else
        r.error = "the take is in its folder, but not in the library: " + why;   // the folder stays: the take isn't lost
    return r;
}

} // namespace keep
} // namespace twirl

#endif // TWIRL_KEEP_HPP_INCLUDED
