#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clock.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/settings.hpp"
#include "tal/testing.hpp"

#include "desk.hpp"
#include "foldercomparison.hpp"
#include "journal.hpp"
#include "operations.hpp"
#include "said.hpp"

// Two folders compared and synchronized: what is found on either side by date and size or by
// contents, where each difference goes in every direction, the steps in their order, what changed
// meanwhile passed over, nothing thrown away once a copy failed, and all of it undone.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using twa::Course;
using twa::Difference;
using twa::Direction;
using twa::FolderComparison;
using twa::Likeness;
using twa::Operation;
using twa::Operations;
using twa::Stage;
using twa::trial::Desk;
using Found = twa::Difference::Found;

// The moment the trials date files from.
const std::chrono::system_clock::time_point dawn{std::chrono::seconds{1'700'000'000}};

// Writes `text` to the file `where` on the disk of `desk`, changed `after` the moment `dawn`.
void date_file(Desk& desk, const std::string& where, const std::string& text, std::chrono::seconds after) {
    desk.write_file(where, text);

    tal::fs::Changing how;

    how.modified = dawn + after;
    tal::wait(desk.loop, desk.memory->change(Path{where}, how));
}

// The files the desk of the trials holds in "/here" and "/there", empty at first.
tal::Port<tal::fs::Files> furnish(Desk& desk) {
    desk.make_folder("/here");
    desk.make_folder("/there");

    return tal::Port<tal::fs::Files>{desk.slow};
}

// Whether `one` found at `place` what is `found`.
bool found_at(const FolderComparison& one, const std::string& place, Found found) {
    const Difference* made = one.difference(place);

    return made != nullptr && made->found == found;
}

// The places of the differences of `one`, in their order.
std::vector<std::string> places_of(const FolderComparison& one) {
    std::vector<std::string> made;

    for (const std::shared_ptr<Difference>& each : one.differences()) made.push_back(each->place);

    return made;
}

// Everything in the folder `where` on the disk of `desk`: its place, what it holds, when it was
// changed; folders by their places alone.
std::set<std::string> held_in(Desk& desk, const std::string& where) {
    std::set<std::string> made;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->walk(Path{where}))) {
        const std::string place = one.where.text().substr(where.size());

        if (one.type == tal::fs::Type::folder) {
            made.insert(place + "/");
        } else {
            const std::string text = tal::text::of(tal::wait(desk.loop, desk.memory->read(one.where)).value());

            made.insert(place + "=" + text + "@" + std::to_string(std::chrono::duration_cast<std::chrono::seconds>(one.modified - dawn).count()));
        }
    }

    return made;
}

// Compares the folders of `desk` anew with `one` and waits until it is done.
void compare(Desk& desk, FolderComparison& one) {
    one.start();
    QUIETED(desk.loop);
}

// Synchronizes in `queue` what `one` came to and waits until the operation ends or asks.
std::shared_ptr<Operation> synchronize(Desk& desk, Operations& queue, const FolderComparison& one) {
    const std::shared_ptr<Operation> made = queue.synchronize(one.files(), twa::sync_steps(one.differences()), one.here(), one.there());

    QUIETED(desk.loop);

    return made;
}

}

// Every difference in every direction: both ways the missing and the newer go to the other side;
// only there, nothing comes here; there as here, what is only there is thrown away and its newer
// versions replaced. Two versions of one day wait unless there is to be as here; a file against a
// folder and what cannot be read stay, whatever is chosen.
TRIAL("Syncing: where a difference goes in every direction") {
    struct Row {
        Found found;
        Course both;
        Course there;
        Course mirror;
    };

    const std::vector<Row> rows{{Found::alike, Course::none, Course::none, Course::none},
                                {Found::only_here, Course::there, Course::there, Course::there},
                                {Found::only_there, Course::here, Course::none, Course::erase},
                                {Found::newer_here, Course::there, Course::there, Course::there},
                                {Found::newer_there, Course::here, Course::none, Course::there},
                                {Found::unlike, Course::undecided, Course::undecided, Course::there},
                                {Found::mixed, Course::none, Course::none, Course::none},
                                {Found::unreadable, Course::none, Course::none, Course::none}};

    for (const Row& row : rows) {
        OUGHT(twa::course_of(row.found, Direction::both) == row.both);
        OUGHT(twa::course_of(row.found, Direction::there) == row.there);
        OUGHT(twa::course_of(row.found, Direction::mirror) == row.mirror);
    }

    OUGHT(twa::courses_of(Found::only_here) == (std::vector<Course>{Course::there, Course::none, Course::erase}));
    OUGHT(twa::courses_of(Found::only_there) == (std::vector<Course>{Course::here, Course::none, Course::erase}));
    OUGHT(twa::courses_of(Found::unlike) == (std::vector<Course>{Course::there, Course::here, Course::none}));
    OUGHT(twa::courses_of(Found::mixed).empty());
    OUGHT(twa::courses_of(Found::unreadable).empty());
}

// By date and size: files are alike within 2 s, newer beyond, unlike with one date and two sizes;
// what is on one side only is one row, a folder with what it holds; a folder against a file is
// mixed; empty folders and hidden files count, the trashes do not; the differences come in the
// order of their places, a folder's own right after one another.
TRIAL("Syncing: two folders compared by date and size") {
    Desk desk;
    const tal::Port<tal::fs::Files> files = furnish(desk);

    for (const char* side : {"/here", "/there"}) {
        desk.make_folder(std::string{side} + "/A");
        desk.make_folder(std::string{side} + "/A/B");
    }

    date_file(desk, "/here/A/same", "one", 0s);
    date_file(desk, "/there/A/same", "two", 2s);
    date_file(desk, "/here/A/later", "one", 3s);
    date_file(desk, "/there/A/later", "one", 0s);
    date_file(desk, "/here/A/B/earlier", "one", 0s);
    date_file(desk, "/there/A/B/earlier", "four", 100s);
    date_file(desk, "/here/sized", "one", 0s);
    date_file(desk, "/there/sized", "three", 0s);
    desk.make_folder("/here/mixed");
    date_file(desk, "/there/mixed", "one", 0s);
    desk.make_folder("/there/C");
    desk.make_folder("/there/C/D");
    date_file(desk, "/there/C/D/1", "12345", 0s);
    date_file(desk, "/there/C/2", "123", 0s);
    desk.make_folder("/here/empty");
    date_file(desk, "/here/.hidden", "h", 0s);
    desk.make_folder("/here/$RECYCLE.BIN");
    desk.make_folder("/here/.Trash-1000");
    desk.make_folder("/here/.twa");
    desk.make_folder("/here/.twa/trash");
    desk.make_folder("/there/.twa");

    FolderComparison one{files, Path{"/here"}, Path{"/there"}};

    compare(desk, one);

    OUGHT(!one.going());
    OUGHT(!one.stopped());
    SAME(places_of(one).size(), std::size_t{7});
    OUGHT(found_at(one, "A/later", Found::newer_here));
    OUGHT(found_at(one, "A/B/earlier", Found::newer_there));
    OUGHT(found_at(one, "sized", Found::unlike));
    OUGHT(found_at(one, "mixed", Found::mixed));
    OUGHT(found_at(one, "C", Found::only_there));
    OUGHT(found_at(one, "empty", Found::only_here));
    OUGHT(found_at(one, ".hidden", Found::only_here));
    SAME(one.difference("C")->files, std::size_t{2});
    SAME(one.difference("C")->bytes, std::uint64_t{8});
    OUGHT(one.difference("C")->here_at == Path{"/here/C"});
    SAME(one.alike().size(), std::size_t{1});
    SAME(one.alike().front()->place, std::string{"A/same"});
    OUGHT(twa::order_of("A/z") < twa::order_of("A b/a"));
    OUGHT(twa::order_of("a2") < twa::order_of("a10"));

    const std::vector<std::string> order = places_of(one);

    OUGHT(std::is_sorted(order.begin(), order.end(), [](const std::string& first, const std::string& second) { return twa::order_of(first) < twa::order_of(second); }));
}

// By contents: files of one size are read whole, also past the first stretch; the same bytes are
// alike whatever their dates, others are told newer by the dates, or unlike with one date. Another
// size needs no reading.
TRIAL("Syncing: two folders compared by contents") {
    Desk desk;
    const tal::Port<tal::fs::Files> files = furnish(desk);
    const std::string big((std::size_t{1} << 20) + 10, 'x');
    std::string other = big;

    other.back() = 'y';
    date_file(desk, "/here/moved", "one", 0s);
    date_file(desk, "/there/moved", "one", 1000s);
    date_file(desk, "/here/changed", "one", 0s);
    date_file(desk, "/there/changed", "two", 0s);
    date_file(desk, "/here/big", big, 100s);
    date_file(desk, "/there/big", other, 0s);
    date_file(desk, "/here/bare", "", 100s);
    date_file(desk, "/there/bare", "", 0s);

    FolderComparison one{files, Path{"/here"}, Path{"/there"}};

    compare(desk, one);
    SAME(one.alike().size(), std::size_t{1});
    one.set_likeness(Likeness::content);
    QUIETED(desk.loop);

    SAME(one.differences().size(), std::size_t{2});
    OUGHT(found_at(one, "changed", Found::unlike));
    OUGHT(found_at(one, "big", Found::newer_here));
    SAME(one.alike().size(), std::size_t{2});
}

// A folder that cannot be read is a difference of its own that goes nowhere, not an empty folder;
// when the folder compared cannot be read, the comparison says why. Stopped, it is not the whole.
TRIAL("Syncing: folders that cannot be read, and a comparison stopped") {
    Desk desk;
    const tal::Port<tal::fs::Files> files = furnish(desk);

    desk.make_folder("/here/A");
    desk.make_folder("/there/A");
    desk.write_file("/here/A/a", "a");
    desk.slow->offline.insert("/there/A");

    FolderComparison one{files, Path{"/here"}, Path{"/there"}};

    one.set_direction(Direction::mirror);
    compare(desk, one);

    SAME(one.differences().size(), std::size_t{1});
    OUGHT(found_at(one, "A", Found::unreadable));
    OUGHT(twa::sync_steps(one.differences()).empty());
    SAME(twa::summed_up(one.differences()).barred, std::size_t{1});

    desk.slow->offline = {"/there"};
    compare(desk, one);

    OUGHT(!one.trouble().empty());
    OUGHT(one.differences().empty());

    desk.slow->offline.clear();
    one.start();
    one.stop();

    OUGHT(one.stopped());
    OUGHT(!one.going());
    QUIETED(desk.loop);
    OUGHT(one.differences().empty());
}

// A course chosen stands until the direction is chosen anew; one a difference may not take is
// refused. The sum counts what goes where, what is replaced and what newer version is lost, and
// the steps come with the new files first and what is thrown away last.
TRIAL("Syncing: courses chosen, their sum and the order of the steps") {
    Desk desk;
    const tal::Port<tal::fs::Files> files = furnish(desk);

    date_file(desk, "/there/a", "12", 0s);
    date_file(desk, "/here/b", "b", 0s);
    date_file(desk, "/there/b", "bb", 50s);
    date_file(desk, "/here/c", "c", 0s);
    date_file(desk, "/here/d", "d", 0s);
    date_file(desk, "/there/d", "dd", 0s);

    FolderComparison one{files, Path{"/here"}, Path{"/there"}};

    compare(desk, one);

    twa::SyncSum sum = twa::summed_up(one.differences());

    SAME(sum.there, std::size_t{1});
    SAME(sum.here, std::size_t{2});
    SAME(sum.undecided, std::size_t{1});
    SAME(sum.replaced, std::size_t{1});
    SAME(sum.outdated, std::size_t{0});

    one.set_courses({"b", "a"}, Course::there);
    OUGHT(one.difference("b")->course == Course::there);
    OUGHT(one.difference("a")->course == Course::here);
    SAME(twa::summed_up(one.differences()).outdated, std::size_t{1});

    one.set_direction(Direction::mirror);
    sum = twa::summed_up(one.differences());
    SAME(sum.there, std::size_t{3});
    SAME(sum.erased(), std::size_t{1});
    SAME(sum.erased_there, std::size_t{1});
    SAME(sum.erased_bytes, std::uint64_t{2});

    const std::vector<twa::SyncStep> steps = twa::sync_steps(one.differences());

    SAME(steps.size(), std::size_t{4});
    OUGHT(steps[0].deed == twa::SyncStep::Deed::copy && steps[0].to == Path{"/there/c"});
    OUGHT(steps[1].deed == twa::SyncStep::Deed::replace && steps[1].to == Path{"/there/b"});
    OUGHT(steps[3].deed == twa::SyncStep::Deed::erase && steps[3].to == Path{"/there/a"});
}

// Synchronized both ways, each side has what the other had, with its dates; the replaced version
// is in the trash; compared again the folders are the same, and undone they are as before.
TRIAL("Syncing: both ways and back") {
    Desk desk;
    const tal::Port<tal::fs::Files> files = furnish(desk);

    date_file(desk, "/here/new", "n", 5s);
    date_file(desk, "/here/both", "old", 0s);
    date_file(desk, "/there/both", "newer", 60s);
    desk.make_folder("/there/F");
    desk.make_folder("/there/F/G");
    date_file(desk, "/there/F/f", "f", 7s);

    const std::set<std::string> here = held_in(desk, "/here");
    const std::set<std::string> there = held_in(desk, "/there");
    Operations queue;
    FolderComparison one{files, Path{"/here"}, Path{"/there"}};

    compare(desk, one);

    const std::shared_ptr<Operation> made = synchronize(desk, queue, one);

    OUGHT(made->stage() == Stage::done);
    OUGHT(made->skipped().empty());
    SAME(made->size(), std::uint64_t{7});
    SAME(held_in(desk, "/here").size(), std::size_t{5});
    OUGHT(held_in(desk, "/here") == held_in(desk, "/there"));
    SAME(desk.memory->trashed().size(), std::size_t{1});

    compare(desk, one);
    OUGHT(one.differences().empty());

    const std::shared_ptr<Operation> back = queue.replay(Operation::Kind::undo, files, made->traces(), "sync");

    QUIETED(desk.loop);

    OUGHT(back->stage() == Stage::done);
    OUGHT(held_in(desk, "/here") == here);
    OUGHT(held_in(desk, "/there") == there);
}

// What changed after the comparison is passed over: a source written anew, a version to be
// replaced that is another now, a place that was free, a folder to be thrown away that holds more.
// Then the rest is done, but nothing is thrown away once a copy did not go.
TRIAL("Syncing: what changed since the comparison is left") {
    Desk desk;
    const tal::Port<tal::fs::Files> files = furnish(desk);

    date_file(desk, "/here/source", "s", 0s);
    date_file(desk, "/here/target", "newer", 90s);
    date_file(desk, "/there/target", "old", 0s);
    date_file(desk, "/here/taken", "t", 0s);
    date_file(desk, "/here/fine", "f", 0s);
    date_file(desk, "/there/gone", "g", 0s);

    Operations queue;
    FolderComparison one{files, Path{"/here"}, Path{"/there"}};

    one.set_direction(Direction::mirror);
    compare(desk, one);
    date_file(desk, "/here/source", "s", 1s);
    date_file(desk, "/there/target", "mine", 0s);
    date_file(desk, "/there/taken", "mine", 0s);

    const std::shared_ptr<Operation> made = synchronize(desk, queue, one);

    OUGHT(made->stage() == Stage::done);
    SAME(made->skipped().size(), std::size_t{4});
    SAME(made->traces().size(), std::size_t{1});
    OUGHT(held_in(desk, "/there") == (std::set<std::string>{"/target=mine@0", "/taken=mine@0", "/fine=f@0", "/gone=g@0"}));
    OUGHT(desk.memory->trashed().empty());

    desk.make_folder("/there/F");
    date_file(desk, "/there/F/1", "1", 0s);
    compare(desk, one);
    date_file(desk, "/there/F/2", "2", 0s);

    const std::shared_ptr<Operation> again = synchronize(desk, queue, one);

    SAME(again->skipped().size(), std::size_t{1});
    OUGHT(again->skipped().front() == Path{"/there/F"});
    OUGHT(held_in(desk, "/there").contains("/F/2=2@0"));
    OUGHT(!held_in(desk, "/there").contains("/gone=g@0"));
}

// A copy that is refused asks as any does; passed over, nothing is thrown away after it, and the
// entry says why it stays. While it is in the queue, the operation works on both folders whole; the
// journal keeps it as one act and counts a version replaced once.
TRIAL("Syncing: nothing thrown away after a copy that failed") {
    Desk desk;
    const tal::Port<tal::fs::Files> files = furnish(desk);

    desk.make_folder("/there/locked");
    desk.make_folder("/here/locked");
    date_file(desk, "/here/locked/new", "n", 0s);
    date_file(desk, "/here/other", "newer", 90s);
    date_file(desk, "/there/other", "old", 0s);
    date_file(desk, "/there/gone", "g", 0s);
    desk.slow->guarded.insert("/there/locked");

    const auto queue_held = std::make_shared<Operations>();
    Operations& queue = *queue_held;
    twa::Journal journal;

    journal.follow(queue_held);

    FolderComparison one{files, Path{"/here"}, Path{"/there"}};

    one.set_direction(Direction::mirror);
    compare(desk, one);

    const std::shared_ptr<Operation> made = synchronize(desk, queue, one);

    OUGHT(made->stage() == Stage::asking);
    OUGHT(queue.occupies(Path{"/here/fresh"}));
    OUGHT(queue.occupies(Path{"/there/gone"}));
    made->answer(twa::Answer::skip);
    QUIETED(desk.loop);

    OUGHT(made->stage() == Stage::done);
    SAME(made->skipped().size(), std::size_t{2});
    OUGHT(!queue.occupies(Path{"/here"}));
    OUGHT(held_in(desk, "/there") == (std::set<std::string>{"/locked/", "/other=newer@90", "/gone=g@0"}));
    SAME(journal.records().size(), std::size_t{1});
    OUGHT(journal.records().front().act == twa::Journal::Act::sync);
    SAME(twa::described(journal.records().front()), twa::said::journal::sync(1, "1"));
}

// A place without a trash: the replaced version goes for good, and what is to be thrown away asks,
// or is settled ahead as the option says.
TRIAL("Syncing: where there is no trash") {
    Desk desk;
    const tal::Port<tal::fs::Files> files = furnish(desk);

    desk.slow->trashless = true;
    date_file(desk, "/here/a", "newer", 90s);
    date_file(desk, "/there/a", "old", 0s);
    date_file(desk, "/there/b", "b", 0s);

    Operations queue;
    FolderComparison one{files, Path{"/here"}, Path{"/there"}};

    one.set_direction(Direction::mirror);
    compare(desk, one);

    const std::shared_ptr<Operation> made = synchronize(desk, queue, one);

    OUGHT(made->stage() == Stage::asking);
    OUGHT(made->question()->concern == twa::Question::Concern::trashless);
    made->answer(twa::Answer::skip);
    QUIETED(desk.loop);
    OUGHT(held_in(desk, "/there") == (std::set<std::string>{"/a=newer@90", "/b=b@0"}));
}

// Trees made at random: there made as here, both hold the same, and undone each is as it was; both
// ways without a file of one date and another size, too.
TRIAL("Syncing: random trees, synchronized and undone") {
    for (unsigned seed = 0; seed < 30; ++seed) {
        Desk desk;
        const tal::Port<tal::fs::Files> files = furnish(desk);
        std::mt19937 chance{seed};
        const auto roll = [&chance](unsigned below) { return static_cast<unsigned>(chance() % below); };

        for (const std::string side : {"/here", "/there"})
            for (const std::string folder : {"/", "/P/", "/P/Q/", "/R/"}) {
                if (folder != "/" && roll(3) == 0) continue;

                if (folder == "/P/Q/" && !tal::wait(desk.loop, desk.memory->look(Path{side + "/P"}))) continue;

                if (folder != "/") desk.make_folder(side + folder.substr(0, folder.size() - 1));

                for (const char* name : {"a", "b", "c", "d"})
                    if (const unsigned kind = roll(4); kind > 0) date_file(desk, side + folder + name, std::string(kind, 'x'), std::chrono::seconds{kind * 10});
            }

        const std::set<std::string> here = held_in(desk, "/here");
        const std::set<std::string> there = held_in(desk, "/there");
        Operations queue;
        FolderComparison one{files, Path{"/here"}, Path{"/there"}};

        one.set_direction(seed % 2 == 0 ? Direction::mirror : Direction::both);
        compare(desk, one);

        const std::shared_ptr<Operation> made = synchronize(desk, queue, one);

        OUGHT(made->stage() == Stage::done);
        OUGHT(made->skipped().empty());
        OUGHT(held_in(desk, "/here") == held_in(desk, "/there"));

        if (seed % 2 == 0) OUGHT(held_in(desk, "/here") == here);

        (void)queue.replay(Operation::Kind::undo, files, made->traces(), "sync");
        QUIETED(desk.loop);
        OUGHT(held_in(desk, "/here") == here);
        OUGHT(held_in(desk, "/there") == there);
    }
}
