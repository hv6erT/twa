#include "twa/invitation.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "twa/codecs.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The core of invitations. Codes, the state from facts, limits and attempts are computed without
// the disk; saving and loading run on a real folder.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;

using Seconds = std::chrono::sys_seconds;

// The moment the given number of seconds after the epoch.
Seconds at(long long seconds) { return Seconds{std::chrono::seconds{seconds}}; }

// Writes a file with the given contents, creating its folders.
void written(const stdfs::path& where, const std::string& what) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << what;
}

// The whole contents of a file.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// Whether every character of the text comes from the given set.
bool within(const std::string& text, std::string_view from) {
    return std::all_of(text.begin(), text.end(), [from](char one) { return from.find(one) != std::string_view::npos; });
}

// A simple invitation made at second 1000, with the usual kinds and the given limits.
Invitation plain(Limits limits = {}) {
    Invitation made;

    made.id = "0123456789abcdef";
    made.name = "Dla Ani";
    made.scope = {"/filmy/Heat (1995)"};
    made.media = usual_media();
    made.made = at(1000);
    made.limits = limits;
    made.key = Key{"abcd", "abcdefghjk"};

    return made;
}

}

// --- Codes ---------------------------------------------------------------------------------------

TRIAL("Invitation: a key from each alphabet has its own length and only its own characters") {
    const Key mixed = coined(Alphabet::mixed, {});
    const Key letters = coined(Alphabet::letters, {});
    const Key digits = coined(Alphabet::digits, {});

    SAME(mixed.label.size(), std::size_t{4});
    SAME(mixed.word.size(), std::size_t{10});
    OUGHT(within(mixed.label + mixed.word, "23456789abcdefghjkmnpqrstuvwxyz"));

    SAME(letters.label.size(), std::size_t{4});
    SAME(letters.word.size(), std::size_t{11});
    OUGHT(within(letters.label + letters.word, "abcdefghjkmnpqrstuvwxyz"));

    SAME(digits.label.size(), std::size_t{4});
    SAME(digits.word.size(), std::size_t{15});
    OUGHT(within(digits.label + digits.word, "0123456789"));

    // Two keys in a row have two different words; with 48 bits a repeat would be a miracle.
    OUGHT(coined(Alphabet::mixed, {}).word != coined(Alphabet::mixed, {}).word);
}

TRIAL("Invitation: a label avoids the taken ones, even when only one is left free") {
    std::set<std::string> taken;

    for (int one = 0; one < 10000; ++one) {
        std::string label = std::to_string(one);

        label.insert(0, 4 - label.size(), '0');

        if (label != "4711") taken.insert(label);
    }

    SAME(coined(Alphabet::digits, taken).label, std::string{"4711"});
}

// A byte beyond the last full multiple is dropped: without that, the digits 0-5 would come from 26
// byte values and 6-9 from 25, and the share of the first six would grow from 0.600 to 0.609. With
// 300 thousand characters that is ten standard deviations; the threshold lies halfway.
TRIAL("Invitation: characters are drawn evenly from the whole alphabet") {
    std::uint64_t low = 0;
    std::uint64_t all = 0;

    for (int one = 0; one < 20000; ++one)
        for (const char each : coined(Alphabet::digits, {}).word) {
            low += each <= '5' ? 1 : 0;
            ++all;
        }

    const double share = static_cast<double>(low) / static_cast<double>(all);

    OUGHT(share > 0.595 && share < 0.6047);
}

TRIAL("Invitation: a key spelled out for dictation and back") {
    const Key one{"k7mx", "ab3cd4ef5g"};

    SAME(spelled(one), std::string{"k7mx-ab3cd-4ef5g"});
    OUGHT(heard(spelled(one)) == one);

    // Letter case, spaces and extra dashes in the word do not matter.
    OUGHT(heard(" K7MX - AB3 CD-4EF\t5G ") == one);
    OUGHT(heard("k7mx-ab3cd4ef5g") == one);

    const Key digits{"0815", "123450987654321"};

    SAME(spelled(digits), std::string{"0815-12345-09876-54321"});
    OUGHT(heard(spelled(digits)) == digits);

    const Key letters{"abcd", "efghjkmnpqr"};

    SAME(spelled(letters), std::string{"abcd-efghj-kmnpq-r"});
    OUGHT(heard(spelled(letters)) == letters);
}

TRIAL("Invitation: a key from another world is not a key") {
    OUGHT(!heard(""));
    OUGHT(!heard("k7mxab3cd4ef5g"));          // no dash
    OUGHT(!heard("k7m-ab3cd-4ef5g"));         // label too short
    OUGHT(!heard("k7mxx-ab3cd-4ef5g"));       // label too long
    OUGHT(!heard("k7mx-ab3cd-4ef5"));         // word too short
    OUGHT(!heard("k7mx-ab3cd-4ef5gh"));       // word too long
    OUGHT(!heard("k7mx-ab0cd-4ef5g"));        // zero is confused with o
    OUGHT(!heard("k7mx-ab1cd-4ef5g"));        // one is confused with l
    OUGHT(!heard("k7mx-abicd-4ef5g"));
    OUGHT(!heard("k7mx-ablcd-4ef5g"));
    OUGHT(!heard("k7mx-abocd-4ef5g"));
    OUGHT(!heard("abcd-012345678901234"));    // a digit word with a letter label
    OUGHT(!heard("0815-1234567890abcde"));    // letters in a digit word
    OUGHT(!heard("ąbcd-ab3cd-4ef5g"));
}

TRIAL("Invitation: a new one has an id, its own label and the usual kinds") {
    std::vector<Invitation> others;

    for (int one = 0; one < 50; ++one)
        others.push_back(fresh(Proposal{"x", {"/x"}, usual_media(), {}, Alphabet::mixed}, others, at(5)));

    std::set<std::string> labels;
    std::set<std::string> ids;

    for (const Invitation& one : others) {
        labels.insert(one.key.label);
        ids.insert(one.id);

        SAME(one.id.size(), std::size_t{16});
        OUGHT(within(one.id, "0123456789abcdef"));
    }

    SAME(labels.size(), std::size_t{50});
    SAME(ids.size(), std::size_t{50});

    Limits limits;

    limits.files = 3;

    const Invitation one = fresh(Proposal{"Dla Ani", {"/filmy/Heat"}, usual_media(), limits, Alphabet::letters}, others, at(77));

    SAME(one.name, std::string{"Dla Ani"});
    OUGHT(one.scope == std::vector<stdfs::path>{"/filmy/Heat"});
    OUGHT(one.media == usual_media());
    OUGHT(one.made == at(77));
    OUGHT(one.limits == limits);
    OUGHT(one.alphabet == Alphabet::letters);
    SAME(one.key.word.size(), std::size_t{11});
    OUGHT(!one.paused && !one.revoked && one.log.empty() && one.use == Use{});
}

// --- State, admission, limits ----------------------------------------------------------------------

TRIAL("Invitation: the state follows from the facts, the strongest first") {
    Limits limits;

    limits.until = at(500);
    limits.files = 2;
    limits.bytes = 100;

    Invitation one = plain(limits);

    OUGHT(state(one, at(499)) == State::active);
    OUGHT(state(one, at(500)) == State::expired);

    one.use.bytes = 100;

    OUGHT(state(one, at(499)) == State::exhausted);
    OUGHT(state(one, at(500)) == State::expired);

    one.use.bytes = 99;
    one.use.files = 2;

    OUGHT(state(one, at(499)) == State::exhausted);

    one.use.files = 1;
    one.use.failures = 5;
    one.use.failed = at(400);

    OUGHT(state(one, at(499)) == State::stalled);

    one.use.bytes = 100;

    OUGHT(state(one, at(499)) == State::exhausted);

    one.paused = true;

    OUGHT(state(one, at(499)) == State::paused);
    OUGHT(state(one, at(600)) == State::paused);

    one.revoked = true;

    OUGHT(state(one, at(499)) == State::revoked);

    // Without limits it is always active.
    OUGHT(state(plain(), at(1'000'000'000)) == State::active);
}

TRIAL("Invitation: five failed attempts in ten minutes stall the label") {
    Invitation one = plain();

    for (int each = 0; each < 4; ++each) failed(one, at(1000 + each * 60));

    SAME(one.use.failures, std::uint32_t{4});
    OUGHT(state(one, at(1200)) == State::active);

    failed(one, at(1300));

    OUGHT(state(one, at(1300)) == State::stalled);
    OUGHT(state(one, at(1899)) == State::stalled);
    OUGHT(state(one, at(1900)) == State::active);
    OUGHT(admitted(one, "ktoś", at(1500)) == Verdict::stalled);

    // After ten calm minutes the counter starts from zero.
    Invitation calm = plain();

    for (int each = 0; each < 4; ++each) failed(calm, at(1000 + each));

    failed(calm, at(1003 + 599));

    SAME(calm.use.failures, std::uint32_t{5});

    Invitation later = plain();

    for (int each = 0; each < 4; ++each) failed(later, at(1000 + each));

    failed(later, at(1003 + 600));

    SAME(later.use.failures, std::uint32_t{1});
    OUGHT(later.use.failed == at(1603));
}

TRIAL("Invitation: the limit of persons counts different computers") {
    Invitation one = plain();

    OUGHT(admitted(one, "anna", at(0)) == Verdict::granted);

    charged(one, "anna", 1, 10);

    OUGHT(admitted(one, "anna", at(0)) == Verdict::granted);
    OUGHT(admitted(one, "bartek", at(0)) == Verdict::crowded);

    charged(one, "anna", 2, 5);

    SAME(one.use.persons.size(), std::size_t{1});
    SAME(one.use.files, std::uint64_t{3});
    SAME(one.use.bytes, std::uint64_t{15});

    one.limits.persons = 2;

    OUGHT(admitted(one, "bartek", at(0)) == Verdict::granted);

    charged(one, "bartek", 0, 0);

    OUGHT(admitted(one, "celina", at(0)) == Verdict::crowded);

    one.limits.persons.reset();

    OUGHT(admitted(one, "celina", at(0)) == Verdict::granted);

    // The state comes before persons: exhausted, expired, paused and revoked each say so.
    Invitation used = plain();

    used.limits.files = 1;
    used.use.files = 1;

    OUGHT(admitted(used, "anna", at(0)) == Verdict::exhausted);

    used.limits.until = at(0);

    OUGHT(admitted(used, "anna", at(0)) == Verdict::expired);

    used.paused = true;

    OUGHT(admitted(used, "anna", at(0)) == Verdict::paused);

    used.revoked = true;

    OUGHT(admitted(used, "anna", at(0)) == Verdict::revoked);
}

TRIAL("Invitation: a started file can be finished even though the invitation is exhausted") {
    Invitation one = plain();

    one.limits.files = 1;
    one.limits.persons = 2;

    const stdfs::path heat = stdfs::path{"Heat (1995)"} / "Heat.mkv";
    const stdfs::path ran = stdfs::path{"Ran (1985)"} / "Ran.mkv";

    OUGHT(!resumed(one, "anna", heat));

    started(one, "anna", heat);

    SAME(one.use.files, std::uint64_t{1});
    OUGHT(one.use.persons == std::vector<std::string>{"anna"});
    OUGHT(resumed(one, "anna", heat));
    OUGHT(!resumed(one, "anna", ran));
    OUGHT(!resumed(one, "bartek", heat));

    OUGHT(admitted(one, "anna", at(0)) == Verdict::exhausted);
    OUGHT(continued(one, "anna", at(0), nullptr) == Verdict::granted);
    OUGHT(continued(one, "anna", at(0), &heat) == Verdict::granted);
    OUGHT(continued(one, "anna", at(0), &ran) == Verdict::exhausted);
    OUGHT(continued(one, "bartek", at(0), nullptr) == Verdict::exhausted);

    // Pausing and revoking have no exceptions.
    one.paused = true;

    OUGHT(continued(one, "anna", at(0), &heat) == Verdict::paused);

    one.revoked = true;

    OUGHT(continued(one, "anna", at(0), &heat) == Verdict::revoked);

    // An active invitation behaves like an ordinary admission.
    Invitation open = plain();

    OUGHT(continued(open, "anna", at(0), &heat) == Verdict::granted);
    OUGHT(continued(open, "bartek", at(0), nullptr) == Verdict::granted);
}

TRIAL("Invitation: a file fits by its kind and by what is left of the limits") {
    Invitation one = plain();

    OUGHT(fits(one, "Heat.mkv", 1'000'000));
    OUGHT(fits(one, "Heat.srt", 10));
    OUGHT(!fits(one, "Heat.flac", 10));
    OUGHT(!fits(one, "notatka.txt", 10));

    one.limits.files = 2;
    one.use.files = 1;

    OUGHT(fits(one, "Heat.mkv", 1));

    one.use.files = 2;

    OUGHT(!fits(one, "Heat.mkv", 1));

    Invitation bytes = plain();

    bytes.limits.bytes = 100;
    bytes.use.bytes = 60;

    OUGHT(fits(bytes, "Heat.mkv", 40));
    OUGHT(!fits(bytes, "Heat.mkv", 41));

    // A size above the whole limit and a size at the edge of the range do not wrap the counter.
    bytes.use.bytes = 0;

    OUGHT(fits(bytes, "Heat.mkv", 100));
    OUGHT(!fits(bytes, "Heat.mkv", 101));
    OUGHT(!fits(bytes, "Heat.mkv", std::numeric_limits<std::uint64_t>::max()));

    bytes.use.bytes = 60;

    OUGHT(!fits(bytes, "Heat.mkv", std::numeric_limits<std::uint64_t>::max() - 30));
}

TRIAL("Invitation: the log keeps the last five hundred entries") {
    Invitation one = plain();

    for (int each = 0; each < 503; ++each) noted(one, at(each), "anna", "plik " + std::to_string(each));

    SAME(one.log.size(), std::size_t{500});
    SAME(one.log.front().what, std::string{"plik 3"});
    OUGHT(one.log.front().when == at(3));
    SAME(one.log.back().what, std::string{"plik 502"});
    SAME(one.log.back().who, std::string{"anna"});
}

// --- Saving ----------------------------------------------------------------------------------------

TRIAL("Invitation: to disk and back, with the words apart and for the owner only") {
    const stdfs::path root = nooked("twa-zaproszenia");

    Limits limits;

    limits.until = at(9000);
    limits.files = 12;
    limits.bytes = 1'000'000'000'000;
    limits.persons = 3;
    limits.speed = 2'000'000;

    Invitation first = plain(limits);

#ifdef _WIN32
    first.scope = {L"C:\\Filmy\\Amélie", L"D:\\Seriale"};
#else
    first.scope = {stdfs::path{std::string{"/filmy/Am\xE9lie"}}, "/seriale"};
#endif
    first.media = {twa::shelf::Media::video, twa::shelf::Media::audio, twa::shelf::Media::book};
    first.use = Use{4, 4096, {"anna", "bartek"}, 2, at(8000), {Begun{"anna", "Heat (1995)/Heat.mkv"}}, {"anna"}};
    first.paused = true;
    first.alphabet = Alphabet::mixed;
    first.key = Key{"k7mx", "ab3cd4ef5g"};
    first.log = {Note{at(8001), "anna", "Heat.mkv"}, Note{at(8002), "bartek", "Heat.srt"}};

    Invitation second = fresh(Proposal{"Bez granic",
                                    {"/muzyka"},
                                    {twa::shelf::Media::audio},
                                    Limits{std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt},
                                    Alphabet::digits},
                              {first}, at(7000));

    second.revoked = true;

    kept(root / "share", twa::codecs::json(), {first, second}).get();

    const std::vector<Invitation> back = recalled(root / "share", twa::codecs::json()).get();

    SAME(back.size(), std::size_t{2});
    OUGHT(back.size() == 2 && back[0] == first && back[1] == second);

    // The word does not get into the invitations file.
    const std::string open = inside(root / "share" / "invitations.json");

    OUGHT(open.find(first.key.word) == std::string::npos);
    OUGHT(open.find(second.key.word) == std::string::npos);
    OUGHT(open.find("\"k7mx\"") != std::string::npos);

#ifndef _WIN32
    const stdfs::perms rights = stdfs::status(root / "share" / "secrets.json").permissions();

    OUGHT((rights & stdfs::perms::all) == (stdfs::perms::owner_read | stdfs::perms::owner_write));
#endif

    // An empty list means empty files, not missing files.
    kept(root / "share", twa::codecs::json(), {}).get();

    OUGHT(recalled(root / "share", twa::codecs::json()).get().empty());
}

TRIAL("Invitation: begun files are kept while it may serve, and forgotten once it ended for good") {
    Limits limits;

    limits.files = 1;
    limits.until = at(5000);

    Invitation one = plain(limits);

    started(one, "anna", "Heat (1995)/Heat.mkv");
    started(one, "bartek", "Heat (1995)/Heat.srt");

    OUGHT(resumed(one, "anna", "Heat (1995)/Heat.mkv"));
    OUGHT(!resumed(one, "anna", "Heat (1995)/Heat.srt"));

    // Used up, the files begun may still be finished.
    closed_out(one, at(2000));

    SAME(one.use.begun.size(), std::size_t{2});

    // Expired: nobody finishes anything any more.
    closed_out(one, at(6000));

    OUGHT(one.use.begun.empty());

    Invitation revoked = plain();

    started(revoked, "anna", "Heat (1995)/Heat.mkv");
    revoked.revoked = true;
    closed_out(revoked, at(2000));

    OUGHT(revoked.use.begun.empty());
}

TRIAL("Invitation: for twa a summary with the newest line of the log, the log itself page by page") {
    using talcite::json::Value;

    Invitation one = plain();

    one.use.begun = {Begun{"anna", "Heat (1995)/Heat.mkv"}};
    one.use.befriended = {"anna"};

    for (int each = 0; each < 250; ++each) noted(one, at(8000 + each), "anna", "plik " + std::to_string(each));

    const Value brief = summarized(one);
    const std::optional<Invitation> back = understood(brief);

    OUGHT(back && back->log.size() == 1 && back->log.front() == one.log.back());
    OUGHT(back && back->use.begun.empty() && back->use.befriended.empty());
    OUGHT(back && back->use.persons == one.use.persons && back->name == one.name);

    const auto lines_of = [&one](std::size_t from) {
        const Value page = logged(one, from);
        const Value* lines = talcite::json::member(page, "log");
        const Value* all = talcite::json::member(page, "logged");

        OUGHT(all != nullptr && all->integer() != nullptr && *all->integer() == 250);

        return lines != nullptr && lines->array() != nullptr ? lines->array()->size() : std::size_t{9999};
    };

    SAME(lines_of(0), std::size_t{100});
    SAME(lines_of(200), std::size_t{50});
    SAME(lines_of(250), std::size_t{0});
    SAME(lines_of(1000), std::size_t{0});

    // The pages put together are the whole log, in order.
    Value whole = brief;
    talcite::json::Array log;

    for (std::size_t from = 0; from < one.log.size(); from += 100) {
        const Value page = logged(one, from);

        for (const Value& line : *talcite::json::member(page, "log")->array()) log.push_back(line);
    }

    *talcite::json::member(whole, "log") = Value{std::move(log)};

    const std::optional<Invitation> joined = understood(whole);

    OUGHT(joined && joined->log == one.log);

    // Without a log there is nothing to show of it.
    OUGHT(understood(summarized(plain())) && understood(summarized(plain()))->log.empty());
}

TRIAL("Invitation: without its word it comes back revoked, and a damaged file means no invitations") {
    const stdfs::path root = nooked("twa-zaproszenia-zgubione");
    const stdfs::path folder = root / "share";

    OUGHT(recalled(folder, twa::codecs::json()).get().empty());

    Invitation one = plain();

    kept(folder, twa::codecs::json(), {one}).get();

    // A lost secrets file.
    stdfs::remove(folder / "secrets.json");

    std::vector<Invitation> back = recalled(folder, twa::codecs::json()).get();

    SAME(back.size(), std::size_t{1});
    OUGHT(!back.empty() && back.front().revoked && back.front().key.word.empty() &&
          back.front().key.label == one.key.label);

    // A damaged secrets file.
    written(folder / "secrets.json", "{ zepsute");

    back = recalled(folder, twa::codecs::json()).get();

    OUGHT(back.size() == 1 && back.front().revoked && back.front().key.word.empty());

    // A word not in base64, and the word of another invitation.
    written(folder / "secrets.json", "{\"version\": 1, \"shielded\": false, \"words\": {\"" + one.id + "\": \"!!\"}}");

    back = recalled(folder, twa::codecs::json()).get();

    OUGHT(back.size() == 1 && back.front().revoked);

    written(folder / "secrets.json", "{\"version\": 1, \"shielded\": false, \"words\": {\"inny\": \"YWJj\"}}");

    back = recalled(folder, twa::codecs::json()).get();

    OUGHT(back.size() == 1 && back.front().revoked);

    // A good word comes back, and the invitation is active again.
    written(folder / "secrets.json", "{\"version\": 1, \"shielded\": false, \"words\": {\"" + one.id + "\": \"YWJj\"}}");

    back = recalled(folder, twa::codecs::json()).get();

    OUGHT(back.size() == 1 && !back.front().revoked && back.front().key.word == "abc");

    // An entry without an id, without a label or with an unknown alphabet drops out; the rest stays.
    written(folder / "invitations.json",
            "{\"version\": 1, \"invitations\": [{\"label\": \"aaaa\", \"alphabet\": \"mixed\"},"
            " {\"id\": \"b\", \"alphabet\": \"mixed\"}, {\"id\": \"c\", \"label\": \"cccc\", \"alphabet\": \"runy\"},"
            " {\"id\": \"" +
                one.id + "\", \"label\": \"dddd\", \"alphabet\": \"letters\", \"media\": \"video,klingon,book\"}]}");

    back = recalled(folder, twa::codecs::json()).get();

    SAME(back.size(), std::size_t{1});
    OUGHT(back.size() == 1 && back.front().key.label == "dddd" && back.front().alphabet == Alphabet::letters &&
          back.front().media == std::vector<twa::shelf::Media>{twa::shelf::Media::video, twa::shelf::Media::book});

    // Another version and a damaged invitations file give nothing.
    written(folder / "invitations.json",
            "{\"version\": 2, \"invitations\": [{\"id\": \"" + one.id + "\", \"label\": \"dddd\", \"alphabet\": \"mixed\"}]}");

    OUGHT(recalled(folder, twa::codecs::json()).get().empty());

    written(folder / "invitations.json", "{ zepsute");

    OUGHT(recalled(folder, twa::codecs::json()).get().empty());
}

TRIAL("Invitation: saving where a file lies is refused") {
    const stdfs::path root = nooked("twa-zaproszenia-odmowa");

    written(root / "share", "plik, nie katalog");

    THREW(kept(root / "share", twa::codecs::json(), {plain()}).get());
}

TRIAL("Invitation: a request in the talk goes there and back, and without a scope it is no request") {
    Limits limits;

    limits.until = at(9000);
    limits.persons.reset();
    limits.speed = 100;

    const Proposal one{"Dla Ani", {"/filmy/Heat", "/filmy/Ran"}, {twa::shelf::Media::video}, limits, Alphabet::digits};

    OUGHT(proposed(described(one)) == one);

    const twa::codecs::Json json = twa::codecs::json();

    // Without kinds the usual ones, without an alphabet letters and digits, without limits one
    // person.
    const std::optional<Proposal> plain_one = proposed(json.decoded(talcite::bytes("{\"scope\": [\"/filmy\"]}")));

    OUGHT(plain_one.has_value());
    OUGHT(plain_one && plain_one->media == usual_media() && plain_one->alphabet == Alphabet::mixed &&
          plain_one->limits == Limits{} && plain_one->name.empty());

    // Empty kinds are empty kinds: a request for an invitation that gives nothing, but that is what
    // was asked for.
    const std::optional<Proposal> bare = proposed(json.decoded(talcite::bytes("{\"scope\": [\"/filmy\"], \"media\": \"\"}")));

    OUGHT(bare && bare->media.empty());

    OUGHT(!proposed(json.decoded(talcite::bytes("{\"name\": \"x\"}"))));
    OUGHT(!proposed(json.decoded(talcite::bytes("{\"scope\": []}"))));
    OUGHT(!proposed(json.decoded(talcite::bytes("{\"scope\": [\"/a\"], \"alphabet\": \"runy\"}"))));
    OUGHT(!proposed(json.decoded(talcite::bytes("[\"/a\"]"))));

    // The state by name, for the talk with twa.
    SAME(named(State::active), std::string_view{"active"});
    SAME(named(State::stalled), std::string_view{"stalled"});
    SAME(named(State::exhausted), std::string_view{"exhausted"});
}

TRIAL("Invitation: a log entry of the wrong shape drops out, the rest stays") {
    const twa::codecs::Json json = twa::codecs::json();

    const std::optional<Invitation> one = understood(json.decoded(talcite::bytes(
        "{\"id\": \"a\", \"label\": \"abcd\", \"alphabet\": \"mixed\", \"log\": [[5, \"anna\"], [\"x\", \"anna\", \"a\"],"
        " [6, \"anna\", \"Heat.mkv\"], [7, \"anna\", \"b\", \"c\"], 8], \"use\": {\"failures\": 99999999999}}")));

    OUGHT(one.has_value());
    OUGHT(one && one->log == std::vector<Note>{Note{at(6), "anna", "Heat.mkv"}});
    OUGHT(one && one->use.failures == 0xffffffffu);
}

TRIAL("Invitation: the daemon's port comes back from the file, and a file of the wrong shape means no port") {
    const stdfs::path root = nooked("twa-zaproszenia-port");
    const twa::codecs::Json json = twa::codecs::json();

    OUGHT(!recalled_port(root, json).get().has_value());

    kept_port(root, json, 41234).get();

    const std::optional<std::uint16_t> back = recalled_port(root, json).get();

    OUGHT(back.has_value());

    if (back) SAME(*back, std::uint16_t{41234});

    for (const std::string_view bad : {R"({"version":1,"port":0})", R"({"version":1,"port":65536})",
                                       R"({"version":1,"port":-5})", R"({"version":2,"port":41234})",
                                       R"({"port":41234})", R"({"version":1,"port":"41234"})", R"({"version":1})",
                                       "nie json"}) {
        written(root / "port.json", std::string{bad});

        OUGHT(!recalled_port(root, json).get().has_value());
    }

    written(root / "port.json", R"({"version":1,"port":65535})");

    OUGHT(recalled_port(root, json).get() == std::optional<std::uint16_t>{65535});

    written(root / "port.json", R"({"version":1,"port":1})");

    OUGHT(recalled_port(root, json).get() == std::optional<std::uint16_t>{1});
}
