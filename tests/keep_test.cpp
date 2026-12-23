// Keep in the plugin (plugins/Twirl/TwirlKeep.hpp): the page's take lands in Takes/Twirl and the library,
// in folders the test points at (ENKERLI_TAKES_DIR, ENKERLI_LIBRARY_DIR), and nothing unsafe is written.
#include "../plugins/Twirl/TwirlKeep.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

static int failures = 0;
static void check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (! ok) ++failures; }
static std::string slurp(const std::filesystem::path& p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }

int main()
{
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / ("twirl-keep-" + std::to_string(std::rand()));
    fs::create_directories(tmp / "takes"); fs::create_directories(tmp / "library");
    setenv("ENKERLI_TAKES_DIR", (tmp / "takes").string().c_str(), 1);
    setenv("ENKERLI_LIBRARY_DIR", (tmp / "library").string().c_str(), 1);
    // take.json = {"format":"mtilt-take"}, take.mid = "MThd"
    const std::string item = R"({"envelope":"enkerli-library-item","id":"twirl-take-abc","kind":"clip","format":"mtilt-take","payload":{"folder":"@@TWIRL_FOLDER@@"}})";
    const std::string msg = "2026-12-23 00-10-00 Take 1\ntwirl-take-abc\n" + item + "\ntake.json eyJmb3JtYXQiOiJtdGlsdC10YWtlIn0=\ntake.mid TVRoZA==\n";
    twirl::keep::Result r = twirl::keep::write(msg);
    const fs::path dir = tmp / "takes" / "Twirl" / "2026-12-23 00-10-00 Take 1";
    check(r.ok && r.error.empty(), "a kept take is written");
    check(slurp(dir / "take.json") == R"({"format":"mtilt-take"})" && slurp(dir / "take.mid") == "MThd", "its files, as the page sent them");
    const std::string written = slurp(tmp / "library" / "items" / "twirl-take-abc.json");
    check(r.item == "twirl-take-abc.json" && written.find("@@TWIRL_FOLDER@@") == std::string::npos
          && written.find(dir.filename().string()) != std::string::npos, "its item in the library, pointing at its folder");
    check(r.js().rfind("window.twirlKept && twirlKept({ok:true,path:", 0) == 0, "and the page hears where");

    r = twirl::keep::write("2026-12-23 00-10-00 Take 1\ntwirl-take-abd\n" + item + "\ntake.json eyJmb3JtYXQiOiJtdGlsdC10YWtlIn0=\n");
    check(r.ok && fs::exists(tmp / "takes" / "Twirl" / "2026-12-23 00-10-00 Take 1 2" / "take.json"), "the same name twice: the second folder gets \" 2\"");
    r = twirl::keep::write("2026-12-23 00-10-00 Take 1\ntwirl-take-abc\n" + item + "\ntake.json eyJmb3JtYXQiOiJtdGlsdC10YWtlIn0=\n");
    check(r.ok && ! r.error.empty() && r.item.empty(), "an item that exists isn't replaced (the take's folder stays)");
    check(! twirl::keep::write("../escape\nx\n" + item + "\ntake.json e30=\n").ok, "no folder outside Takes/Twirl");
    check(! twirl::keep::write("ok\nx2\n" + item + "\n../take.json e30=\n").ok && ! twirl::keep::write("ok2\nx3\n" + item + "\n.hidden e30=\n").ok,
          "no file outside its folder, nothing hidden");
    check(! twirl::keep::write("ok3\nx4\n{\"envelope\":\"other\"}\ntake.json e30=\n").ok, "only a library item");
    check(! twirl::keep::write("ok4\nx5\n" + item + "\nnotes.txt e30=\n").ok && ! fs::exists(tmp / "takes" / "Twirl" / "ok4"),
          "no take.json or take.mid: nothing kept");
    fs::remove_all(tmp);
    return failures ? 1 : 0;
}
