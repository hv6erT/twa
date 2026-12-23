#include <algorithm>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/text.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "operations.hpp"
#include "renaming.hpp"
#include "said.hpp"

// Renaming many entries at once: the names a mask, a replacement and a case make, those that are
// wrong and why, the order in which they are given, and the queue giving them, passing over what is
// refused without leaving an entry under a passing name, and taking them back.

namespace {

using tal::Path;
using twa::Answer;
using twa::Casing;
using twa::NewName;
using twa::Operation;
using twa::Operations;
using twa::Renaming;
using twa::RenameRules;
using twa::RenameStep;
using twa::Stage;
using twa::trial::Desk;

namespace said = twa::said::renaming;

// The 14th of August 2026 at 9:05:07 in the time of this place.
std::chrono::system_clock::time_point august() {
    std::tm fields{};

    fields.tm_year = 126;
    fields.tm_mon = 7;
    fields.tm_mday = 14;
    fields.tm_hour = 9;
    fields.tm_min = 5;
    fields.tm_sec = 7;
    fields.tm_isdst = -1;

    return std::chrono::system_clock::from_time_t(std::mktime(&fields));
}

// A renaming of the entries `paths`, changed in August; one ending in "/" is a folder.
Renaming renaming_of(const std::vector<std::string>& paths) {
    Renaming made;

    for (const std::string& path : paths) {
        tal::fs::Entry one;

        one.type = path.back() == '/' ? tal::fs::Type::folder : tal::fs::Type::file;
        one.where = Path{path};
        one.modified = august();
        made.held[one.where.parent().text()].emplace_back(one.where.name());
        made.entries.push_back(std::move(one));
    }

    return made;
}

// The names `rules` give to the entries `paths`, a wrong one with "!" and why after it.
std::vector<std::string> named(const std::vector<std::string>& paths, const RenameRules& rules, bool windows = false) {
    Renaming one = renaming_of(paths);
    std::vector<std::string> made;

    one.rules = rules;

    for (const NewName& name : twa::new_names(one, windows)) made.push_back(name.flaw.empty() ? name.name : name.name + "!" + name.flaw);

    return made;
}

// The name the mask `mask` gives to `path`.
std::string masked(const std::string& path, const std::string& mask) {
    RenameRules rules;

    rules.mask = mask;

    return named({path}, rules).front();
}

// The steps `one` takes, each as "from > to", with the number of its ring before it when it has
// one.
std::vector<std::string> stepped(const std::vector<RenameStep>& steps) {
    std::vector<std::string> made;

    for (const RenameStep& one : steps) made.push_back((one.ring != 0 ? std::to_string(one.ring) + ": " : std::string{}) + one.from.text() + " > " + one.to.text());

    return made;
}

// The steps that give the entries `paths` the names `names`.
std::vector<RenameStep> steps_of(const std::vector<std::string>& paths, const std::vector<std::string>& names, bool windows = false) {
    std::vector<NewName> made;

    for (std::size_t at = 0; at < names.size(); ++at) made.push_back(NewName{names[at], {}, names[at] != Path{paths[at]}.name()});

    return twa::rename_steps(renaming_of(paths), made, windows);
}

// Whether something stands at `where` on the disk of `desk`.
bool there(Desk& desk, const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

// The text of the file `where` on the disk of `desk`, or "none".
std::string text_of(Desk& desk, const char* where) {
    const std::optional<tal::Bytes> bytes = there(desk, where) ? tal::wait(desk.loop, desk.memory->read(Path{where})) : std::nullopt;

    return bytes ? tal::text::of(*bytes) : std::string{"none"};
}

}

// Each field of a mask: the name whole and by its characters, the extension with its dot (none of
// a folder or a hidden file), the counter, the day of change as it is written, the folder; "[[" is
// a bracket. A field that is none, or lacks its bracket, is at fault and changes no name.
TRIAL("Renaming: the fields of a mask") {
    SAME(masked("/h/Trip/Plaża.JPG", "[N][E]"), std::string{"Plaża.JPG"});
    SAME(masked("/h/Trip/Plaża.JPG", "[N4-]x[E]"), std::string{"żax.JPG"});
    SAME(masked("/h/Trip/Plaża.JPG", "[N2-4]-[n1]"), std::string{"laż-P"});
    SAME(masked("/h/Trip/Plaża.JPG", "[N9-]a"), std::string{"a"});
    SAME(masked("/h/Trip/Plaża.JPG", "[P] [P1-2][e]"), std::string{"Trip Tr.JPG"});
    SAME(masked("/h/Trip/a.JPG", "[D]"), std::string{"2026-08-14"});
    SAME(masked("/h/Trip/a.JPG", "[D:DD.MM.YY hhmmss]"), std::string{"14.08.26 090507"});
    SAME(masked("/h/Trip/a.JPG", "[D:RRRR][C]"), std::string{"20261"});
    SAME(masked("/h/Trip/a.JPG", "[[N] [N]"), std::string{"[N] a"});
    SAME(masked("/h/v1.2/", "[N]x[E]"), std::string{"v1.2x"});
    SAME(masked("/h/.profile", "[N]x[E]"), std::string{".profilex"});

    RenameRules rules;

    for (const char* wrong : {"[X]", "[N", "[N0]", "[N5-2]", "[E1]", "[C2]", "[D:]", "[D-]", "[]"}) {
        rules.mask = wrong;

        OUGHT(!twa::rules_fault(rules).empty());
        SAME(named({"/h/a.txt"}, rules).front(), std::string{"a.txt"});
    }

    rules.mask = "[N";

    SAME(twa::rules_fault(rules), said::unclosed());

    rules.mask = "a[Xy]";

    SAME(twa::rules_fault(rules), said::unknown("[Xy]"));
}

// The counter goes in the order of the entries by its start, step and digits, and files of one
// folder that differ in their extension alone share its number; folders and other folders' files
// do not.
TRIAL("Renaming: the counter") {
    RenameRules rules;

    rules.mask = "[C][E]";
    rules.digits = "3";

    SAME(named({"/h/b.mkv", "/h/a.mkv", "/h/b.srt", "/h/b/", "/h/B/b.mkv"}, rules), (std::vector<std::string>{"001.mkv", "002.mkv", "001.srt", "003", "004.mkv"}));

    rules.start = "10";
    rules.step = "-5";
    rules.digits = "1";

    SAME(named({"/h/a", "/h/b", "/h/c", "/h/d"}, rules), (std::vector<std::string>{"10", "5", "0", "-5"}));

    for (const char* wrong : {"", "x", "1.5", "99999999999999999999"}) {
        rules.start = wrong;

        SAME(twa::rules_fault(rules), said::uncounted());
    }

    SAME(twa::first_digits(9), std::string{"1"});
    SAME(twa::first_digits(10), std::string{"2"});
}

// Find and replace goes over the name without its extension, after the mask: text without case
// unless it counts, or an expression with its groups; then the case of the name and of the
// extension.
TRIAL("Renaming: found and replaced, and the case") {
    RenameRules rules;

    rules.find = "img_";
    rules.replacement = "$1 ";

    SAME(named({"/h/IMG_1 img_2.img_"}, rules).front(), std::string{"$1 1 $1 2.img_"});

    rules.cased = true;

    SAME(named({"/h/IMG_1 img_2.jpg"}, rules).front(), std::string{"IMG_1 $1 2.jpg"});

    rules = RenameRules{};
    rules.pattern = true;
    rules.find = R"(^(\w+)\.(s\d+e\d+).*)";
    rules.replacement = "$1 $2 [$&$$$3";

    SAME(named({"/h/Dark.S01E01.1080p.WEB.mkv"}, rules).front(), std::string{"Dark S01E01 [Dark.S01E01.1080p.WEB$.mkv"});

    rules.find = "$";
    rules.replacement = " (kopia)";

    SAME(named({"/h/żółw.txt"}, rules).front(), std::string{"żółw (kopia).txt"});

    rules.find = "ŻÓ";
    rules.replacement.clear();

    SAME(named({"/h/żółw.txt"}, rules).front(), std::string{"łw.txt"});

    rules.find = "(";

    OUGHT(!twa::rules_fault(rules).empty());

    const auto cased = [](Casing name, Casing extension) {
        RenameRules made;

        made.name = name;
        made.extension = extension;

        return named({"/h/łÓDŹ i don't_know 2nd.JpG"}, made).front();
    };

    SAME(cased(Casing::lower, Casing::upper), std::string{"łódź i don't_know 2nd.JPG"});
    SAME(cased(Casing::upper, Casing::lower), std::string{"ŁÓDŹ I DON'T_KNOW 2ND.jpg"});
    SAME(cased(Casing::first, Casing::kept), std::string{"Łódź i don't_know 2nd.JpG"});
    SAME(cased(Casing::words, Casing::kept), std::string{"Łódź I Don't_Know 2nd.JpG"});
}

// A name is wrong when the system would not take it, when it comes twice, or when an entry that
// keeps it has it; not when that entry gives it up, nor when only its case changes. A name that
// stays is never wrong of itself.
TRIAL("Renaming: names that are wrong") {
    RenameRules rules;

    rules.mask = "x[E]";

    SAME(named({"/h/a.txt", "/h/b.txt", "/h/c.md", "/k/a.txt"}, rules), (std::vector<std::string>{"x.txt!" + twa::said::sending::repeated(), "x.txt!" + twa::said::sending::repeated(), "x.md", "x.txt"}));

    rules.mask = "a/b";

    OUGHT(named({"/h/a.txt"}, rules).front().find('!') != std::string::npos);

    rules.mask = "[E]";

    SAME(named({"/h/a"}, rules).front(), "!" + twa::said::forms::flaw::empty());

    Renaming one = renaming_of({"/h/1.txt", "/h/2.txt", "/h/A.txt"});

    one.held["/h"].emplace_back("3.txt");
    one.rules.mask = "[C][E]";
    one.rules.start = "2";

    const std::vector<NewName> shifted = twa::new_names(one, false);

    SAME(shifted[0].flaw, std::string{});
    SAME(shifted[1].flaw, said::taken());
    OUGHT(!twa::renamable(one, shifted));
    SAME(twa::renaming_summed(one, shifted), said::conflicts(1, "1"));

    one.rules = RenameRules{};
    one.rules.name = Casing::lower;

    const std::vector<NewName> lowered = twa::new_names(one, true);

    SAME(lowered[2], (NewName{"a.txt", {}, true}));
    OUGHT(twa::renamable(one, lowered));
    SAME(twa::renaming_summed(one, lowered), said::fresh(1, "1"));

    one.rules = RenameRules{};
    one.held["/h"].emplace_back("a?.txt");

    SAME(twa::renaming_summed(one, twa::new_names(one, true)), said::unchanged());
    OUGHT(!twa::renamable(one, twa::new_names(one, true)));
}

// A name is let go before it is given; names that go round pass one entry aside, under a name no
// other has; an entry in a folder goes before the folder; case alone is one step.
TRIAL("Renaming: the order of the steps") {
    SAME(stepped(steps_of({"/h/1", "/h/2", "/h/3"}, {"2", "3", "4"})), (std::vector<std::string>{"/h/3 > /h/4", "/h/2 > /h/3", "/h/1 > /h/2"}));
    SAME(stepped(steps_of({"/h/a", "/h/b", "/h/.twa-rename-1"}, {"b", "a", ".twa-rename-1"})),
         (std::vector<std::string>{"1: /h/a > /h/.twa-rename-2", "1: /h/b > /h/a", "1: /h/.twa-rename-2 > /h/b"}));
    SAME(stepped(steps_of({"/h/a", "/h/b", "/h/c"}, {"b", "c", "a"})),
         (std::vector<std::string>{"1: /h/a > /h/.twa-rename-1", "1: /h/c > /h/a", "1: /h/b > /h/c", "1: /h/.twa-rename-1 > /h/b"}));
    SAME(stepped(steps_of({"/h/A/", "/h/A/x"}, {"B", "y"})), (std::vector<std::string>{"/h/A/x > /h/A/y", "/h/A > /h/B"}));
    SAME(stepped(steps_of({"/h/A.JPG"}, {"a.jpg"}, true)), (std::vector<std::string>{"/h/A.JPG > /h/a.jpg"}));
}

// The queue gives the names as one operation, places changed and all, and takes them all back; its
// words count the entries, not the steps.
TRIAL("Renaming: given by the queue and taken back") {
    Desk desk;

    desk.write_file("/home/a", "A");
    desk.write_file("/home/b", "B");
    desk.write_file("/home/c", "C");

    const tal::Port<tal::fs::Files> files{desk.memory};
    Operations queue;
    const std::shared_ptr<Operation> naming = queue.rename(files, steps_of({"/home/a", "/home/b", "/home/c"}, {"b", "a", "d"}), 3, "home");

    SAME(twa::described(*naming), twa::said::operations::rename(3, "3", "home"));
    QUIETED(desk.loop);

    SAME(naming->stage(), Stage::done);
    SAME(text_of(desk, "/home/a"), std::string{"B"});
    SAME(text_of(desk, "/home/b"), std::string{"A"});
    SAME(text_of(desk, "/home/d"), std::string{"C"});
    SAME(twa::ended_said(*naming), twa::said::operations::ended_rename(3, "3", "home"));

    (void)queue.replay(Operation::Kind::undo, files, naming->traces(), "back");
    QUIETED(desk.loop);

    SAME(text_of(desk, "/home/a"), std::string{"A"});
    SAME(text_of(desk, "/home/b"), std::string{"B"});
    SAME(text_of(desk, "/home/c"), std::string{"C"});
    OUGHT(!there(desk, "/home/.twa-rename-1"));
}

// An entry the system refuses to rename asks; passed over, what waited for its name is passed over
// too, and names changing places all go back, none left under a passing name, whether it is passed
// over or the whole is stopped.
TRIAL("Renaming: one refused, with those that waited for it") {
    Desk desk;

    for (const char* one : {"1", "2", "3", "a", "b", "c", "z"}) desk.write_file(std::string{"/home/"} + one, one);

    desk.slow->guarded = {"/home/2", "/home/b"};

    const tal::Port<tal::fs::Files> files{desk.slow};
    Operations queue;
    const std::shared_ptr<Operation> naming =
        queue.rename(files, steps_of({"/home/1", "/home/2", "/home/3", "/home/a", "/home/b", "/home/c", "/home/z"}, {"2", "3", "4", "b", "c", "a", "y"}), 7, "home");

    QUIETED(desk.loop);

    OUGHT(naming->question().has_value());
    OUGHT(naming->question()->source.where == Path{"/home/2"});

    naming->answer(Answer::skip);
    QUIETED(desk.loop);

    OUGHT(naming->question().has_value());
    OUGHT(naming->question()->source.where == Path{"/home/b"});

    naming->answer(Answer::skip);
    QUIETED(desk.loop);

    SAME(naming->stage(), Stage::done);

    for (const char* one : {"1", "2", "a", "b", "c"}) SAME(text_of(desk, (std::string{"/home/"} + one).c_str()), std::string{one});

    SAME(text_of(desk, "/home/4"), std::string{"3"});
    SAME(text_of(desk, "/home/y"), std::string{"z"});
    OUGHT(!there(desk, "/home/.twa-rename-1"));
    SAME(naming->skipped().size(), std::size_t{5});
    SAME(naming->traces().size(), std::size_t{2});
    SAME(twa::ended_said(*naming), twa::said::operations::ended_rename(2, "2", "home"));

    const std::shared_ptr<Operation> stopped = queue.rename(files, steps_of({"/home/a", "/home/b", "/home/c"}, {"b", "c", "a"}), 3, "home");

    QUIETED(desk.loop);
    stopped->answer(Answer::abort);
    QUIETED(desk.loop);

    SAME(stopped->stage(), Stage::failed);

    for (const char* one : {"a", "b", "c"}) SAME(text_of(desk, (std::string{"/home/"} + one).c_str()), std::string{one});

    OUGHT(stopped->traces().empty());
    OUGHT(!there(desk, "/home/.twa-rename-1"));
}
