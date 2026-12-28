#include "desk.hpp"

#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>

#include "tal/executor.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "mainmenu.hpp"
#include "preset.hpp"
#include "said.hpp"
#include "spinner.hpp"

namespace twa::trial {

// Lets every list and read held so far go on, and stops holding the next lists.
void Slow::release() {
    held_ = false;

    std::vector<tal::Pending<void>> open = std::move(gates_);

    gates_.clear();

    for (tal::Pending<void>& one : open) one.settle();
}

// What the slow disk is asked for keeps the paths it was given from the call on (`do_list` and the
// like take them by value), as the disks of tal do.
//
// The entries of `folder` from the disk in memory, once released while lists are held, each named
// in `sizes` of that size (as some disks give folders sizes of their own) and in `born` of that day
// of birth (none for a disk that keeps none), without rights when `rightless`.
tal::Task<std::vector<tal::fs::Entry>> Slow::do_list(tal::Path folder) {
    const tal::Path wanted = folder;

    for (const std::string& one : offline)
        if (wanted.same(tal::Path{one}) || wanted.within(tal::Path{one})) throw tal::Trouble{tal::Kind::broken, "The server does not answer.", wanted.text()};

    if (held_ || held_folders.contains(wanted.text())) {
        tal::Pending<void> gate;

        gates_.push_back(gate);
        ++waiting_;

        tal::Task<void> waited = gate.task();

        co_await std::move(waited);
        --waiting_;
    }

    tal::Task<std::vector<tal::fs::Entry>> listing = memory_->list(wanted);
    std::vector<tal::fs::Entry> made = co_await std::move(listing);

    for (tal::fs::Entry& one : made) {
        if (const auto size = sizes.find(std::string{one.where.name()}); size != sizes.end()) one.size = size->second;

        if (const auto day = born.find(std::string{one.where.name()}); day != born.end()) one.created = day->second;
    }

    if (rightless)
        for (tal::fs::Entry& one : made) one.rights.reset();

    co_return made;
}

// Waits until released, counted among those waiting.
tal::Task<void> Slow::wait_at_gate() {
    tal::Pending<void> gate;

    gates_.push_back(gate);
    ++waiting_;

    tal::Task<void> waited = gate.task();

    co_await std::move(waited);
    --waiting_;
}

// The listing of a folder of a slow disk in portions of `portion`: the folder listed whole first
// (`Slow::list`), then given a portion at a time, each after `late`; with `rest_held`, the portions
// after the first once released; with `rest_broken`, none after the first, the server gone.
class Parted : public tal::fs::Listed {
public:
    Parted(Slow& slow, tal::Path folder) : slow_(slow), folder_(std::move(folder)) {}

    // The next portion, none at the end.
    tal::Task<std::vector<tal::fs::Entry>> next() override {
        if (!listed_) {
            tal::Task<std::vector<tal::fs::Entry>> listing = slow_.list(folder_);

            all_ = co_await std::move(listing);
            listed_ = true;
        }

        if (slow_.late.count() > 0) co_await tal::after(slow_.late);

        if (given_ > 0 && slow_.rest_broken) throw tal::Trouble{tal::Kind::broken, "The server does not answer.", folder_.text()};

        if (given_ > 0 && slow_.rest_held && given_ < all_.size()) {
            tal::Task<void> waited = slow_.wait_at_gate();

            co_await std::move(waited);
        }

        const std::size_t end = std::min(all_.size(), given_ + slow_.portion);
        std::vector<tal::fs::Entry> made(all_.begin() + static_cast<std::ptrdiff_t>(given_), all_.begin() + static_cast<std::ptrdiff_t>(end));

        given_ = end;

        co_return made;
    }

private:
    Slow& slow_;
    tal::Path folder_;
    std::vector<tal::fs::Entry> all_;
    std::size_t given_ = 0;
    bool listed_ = false;
};

// The entries of `folder` a part at a time when `portion` asks for parts (`Parted`), else whole.
tal::fs::Listing Slow::listing(const tal::Path& folder, std::size_t most) {
    if (portion == 0) return tal::fs::Files::listing(folder, most);

    return tal::fs::Listing{std::make_shared<Parted>(*this, folder)};
}

// The bytes `part` of `file` of the disk in memory, after `late`; once released when the file is
// one of `held_files`. Each read is noted in `reads`.
tal::Task<std::optional<tal::Bytes>> Slow::do_read(tal::Path file, tal::fs::Range part) {
    const tal::Path wanted = file;

    reads.emplace_back(wanted.text(), part);

    if (held_files.contains(wanted.text())) {
        tal::Pending<void> gate;

        gates_.push_back(gate);
        ++waiting_;

        tal::Task<void> waited = gate.task();

        co_await std::move(waited);
        --waiting_;
    }

    if (late.count() > 0) co_await tal::after(late);

    tal::Task<std::optional<tal::Bytes>> reading = memory_->read(wanted, part);

    co_return co_await std::move(reading);
}

// A watch of `folder` on the disk in memory, none when `unwatched`.
tal::Task<tal::fs::Watch> Slow::do_watch(tal::Path folder, bool deep) {
    if (unwatched) co_return tal::fs::Watch{};

    co_return co_await memory_->watch(folder, deep);
}

// Lets every copy, move and removal held so far go on, and stops holding the next ones.
void Slow::thaw() {
    frozen_ = false;
    volumes_held = false;
    known_held = false;

    std::vector<tal::Pending<void>> open = std::move(dams_);

    dams_.clear();

    for (tal::Pending<void>& one : open) one.settle();
}

// Waits, while frozen, until thawed.
tal::Task<void> Slow::stall() {
    if (!frozen_) co_return;

    tal::Pending<void> dam;

    dams_.push_back(dam);
    ++stalled_;

    tal::Task<void> waited = dam.task();

    co_await std::move(waited);
    --stalled_;
}

// Every entry below `folder` on the disk in memory, each named in `sizes` of that size.
tal::Task<std::vector<tal::fs::Entry>> Slow::do_walk(tal::Path folder) {
    const tal::Path wanted = folder;
    tal::Task<std::vector<tal::fs::Entry>> walking = memory_->walk(wanted);
    std::vector<tal::fs::Entry> made = co_await std::move(walking);

    for (tal::fs::Entry& one : made)
        if (const auto size = sizes.find(std::string{one.where.name()}); size != sizes.end()) one.size = size->second;

    if (rightless)
        for (tal::fs::Entry& one : made) one.rights.reset();

    co_return made;
}

// The entry at `one` on the disk in memory, without rights when `rightless`, as on Windows.
tal::Task<std::optional<tal::fs::Entry>> Slow::do_look(tal::Path one) {
    const tal::Path wanted = one;
    if (late.count() > 0) co_await tal::after(late);

    tal::Task<std::optional<tal::fs::Entry>> looking = memory_->look(wanted);
    std::optional<tal::fs::Entry> made = co_await std::move(looking);

    if (made && rightless) made->rights.reset();

    co_return made;
}

// The volumes `added`, then those of the disk in memory.
tal::Task<std::vector<tal::fs::Volume>> Slow::volumes() {
    std::vector<tal::fs::Volume> found = added;
    const std::vector<tal::fs::Volume> held = co_await memory_->volumes();

    found.insert(found.end(), held.begin(), held.end());

    co_return found;
}

// The known folder `which` of the disk in memory; with `known_held`, once thawed.
tal::Task<std::optional<tal::Path>> Slow::known(tal::fs::Known which) {
    if (known_held) {
        tal::Pending<void> dam;

        dams_.push_back(dam);
        ++stalled_;

        tal::Task<void> waited = dam.task();

        co_await std::move(waited);
        --stalled_;
    }

    tal::Task<std::optional<tal::Path>> asking = memory_->known(which);
    std::optional<tal::Path> found = co_await std::move(asking);

    co_return found;
}

// The volume of `one`: the innermost of `added` that holds it, as it is; else the root named in
// `roots` for the longest folder there that holds it, or else that of the disk in memory, of
// `volume_size` with `volume_free` left when they are given; with `volumes_held`, once thawed.
tal::Task<tal::fs::Volume> Slow::do_volume(tal::Path one) {
    const tal::Path asked = one;

    if (volumes_held) {
        tal::Pending<void> dam;

        dams_.push_back(dam);
        ++stalled_;

        tal::Task<void> waited = dam.task();

        co_await std::move(waited);
        --stalled_;
    }

    std::string root;
    std::size_t longest = 0;

    for (const auto& [folder, named] : roots)
        if (asked.within(tal::Path{folder}) && folder.size() >= longest) {
            root = named;
            longest = folder.size();
        }

    const tal::fs::Volume* own = nullptr;

    for (const tal::fs::Volume& each : added)
        if (asked.within(each.where) && (own == nullptr || each.where.text().size() > own->where.text().size())) own = &each;

    if (own != nullptr) co_return *own;

    tal::Task<tal::fs::Volume> asking = memory_->volume(asked);
    tal::fs::Volume made = co_await std::move(asking);

    if (!root.empty()) made.where = tal::Path{root};

    made.remote = made.remote || remote;

    if (volume_size > 0) {
        made.total = volume_size;
        made.free = volume_free;
    }

    co_return made;
}

// Moves `from` to `to` on the disk in memory, once thawed while frozen.
tal::Task<void> Slow::do_move(tal::Path from, tal::Path to, tal::fs::Moving how) {
    const tal::Path source = from;
    const tal::Path target = to;
    tal::Task<void> waited = stall();

    co_await std::move(waited);
    refuse_guarded(source);
    refuse_guarded(target);

    tal::Task<void> moving = memory_->move(source, target, how);

    co_await std::move(moving);
}

// Copies `from` to `to` on the disk in memory, once thawed while frozen.
tal::Task<void> Slow::do_copy(tal::Path from, tal::Path to, tal::fs::Copying how) {
    const tal::Path source = from;
    const tal::Path target = to;
    tal::Task<void> waited = stall();

    co_await std::move(waited);
    refuse_guarded(target);

    tal::Task<void> copying = memory_->copy(source, target, how);

    co_await std::move(copying);
}

// Writes `file` on the disk in memory, once thawed while frozen.
tal::Task<void> Slow::do_write(tal::Path file, tal::Bytes what, tal::fs::Writing how) {
    const tal::Path into = file;
    tal::Bytes kept = std::move(what);
    tal::Task<void> waited = stall();

    co_await std::move(waited);
    refuse_guarded(into);

    tal::Task<void> writing = memory_->write(into, std::move(kept), how);

    co_await std::move(writing);
}

// Removes `what` from the disk in memory, once thawed while frozen; with `trashless`, a removal
// into the trash is refused as where a medium has none.
tal::Task<void> Slow::do_remove(tal::Path what, tal::fs::Removing how) {
    const tal::Path gone = what;
    tal::Task<void> waited = stall();

    co_await std::move(waited);

    if (trashless && how.trash) throw tal::Trouble{tal::Kind::unsupported, "There is no trash here.", gone.text()};

    refuse_guarded(gone);

    tal::Task<void> refusing = refuse_fastened(gone);

    co_await std::move(refusing);

    tal::Task<void> removing = memory_->remove(gone, how);

    co_await std::move(removing);
}

// Throws `what` into the trash of the memory, telling where it went, once thawed while frozen; with
// `trashless` refused as where a medium has none.
tal::Task<tal::fs::Trashed> Slow::do_trash(tal::Path what) {
    const tal::Path gone = what;
    tal::Task<void> waited = stall();

    co_await std::move(waited);

    if (trashless) throw tal::Trouble{tal::Kind::unsupported, "There is no trash here.", gone.text()};

    refuse_guarded(gone);

    tal::Task<tal::fs::Trashed> throwing = memory_->trash(gone);

    co_return co_await std::move(throwing);
}

// Opens `file` of the disk in memory, unless it is to be written and lies where changes are
// refused.
tal::Task<tal::fs::File> Slow::do_open(tal::Path file, tal::fs::Mode how) {
    const tal::Path opened = file;

    if (how != tal::fs::Mode::read) refuse_guarded(opened);

    tal::Task<tal::fs::File> opening = memory_->open(opened, how);

    co_return co_await std::move(opening);
}

// Makes the folder `folder` on the disk in memory, unless it lies where changes are refused.
tal::Task<void> Slow::do_make(tal::Path folder) {
    const tal::Path made = folder;

    refuse_guarded(made);

    tal::Task<void> making = memory_->make(made);

    co_await std::move(making);
}

// Changes the properties of `what` on the disk in memory, unless it lies where changes are refused.
tal::Task<void> Slow::do_change(tal::Path what, tal::fs::Changing how) {
    const tal::Path changed = what;

    refuse_guarded(changed);

    tal::Task<void> changing = memory_->change(changed, std::move(how));

    co_await std::move(changing);
}

// Makes a link at `where` to `onto` on the disk in memory, unless it lies where changes are
// refused.
tal::Task<void> Slow::do_link(tal::Path where, tal::Path onto) {
    const tal::Path made = where;
    const tal::Path target = onto;

    refuse_guarded(made);

    tal::Task<void> linking = memory_->link(made, target);

    co_await std::move(linking);
}

// Refuses access, as a system refuses an account without the rights, to a change of `one` when it
// lies in a folder of `guarded`.
void Slow::refuse_guarded(const tal::Path& one) const {
    for (const std::string& folder : guarded)
        if (one.within(tal::Path{folder})) throw tal::Trouble{tal::Kind::denied, "Access is denied.", one.text()};
}

// With `fastening`, refuses access, as Windows does, to the removal of a read-only file, or of a
// folder holding one.
tal::Task<void> Slow::refuse_fastened(tal::Path what) {
    if (!fastening) co_return;

    tal::Task<std::optional<tal::fs::Entry>> looking = memory_->look(what);
    const std::optional<tal::fs::Entry> found = co_await std::move(looking);

    if (!found) co_return;

    if (found->attributes.readonly) throw tal::Trouble{tal::Kind::denied, "Access is denied.", what.text()};

    if (found->type != tal::fs::Type::folder) co_return;

    tal::Task<std::vector<tal::fs::Entry>> walking = memory_->walk(what);

    for (const tal::fs::Entry& inner : co_await std::move(walking))
        if (inner.attributes.readonly) throw tal::Trouble{tal::Kind::denied, "Access is denied.", inner.where.text()};
}

// Gives an entry back from the trash of the memory, once thawed while frozen, unless it goes where
// changes are refused.
tal::Task<void> Slow::do_restore(tal::fs::Trashed one, tal::fs::Conflict how) {
    const tal::fs::Trashed given = one;
    tal::Task<void> waited = stall();

    co_await std::move(waited);

    refuse_guarded(given.from);

    tal::Task<void> restoring = memory_->restore(given, how);

    co_await std::move(restoring);
}

// Removes an entry from the trash of the memory for good, once thawed while frozen.
tal::Task<void> Slow::do_erase(tal::fs::Trashed one) {
    const tal::fs::Trashed given = one;
    tal::Task<void> waited = stall();

    co_await std::move(waited);

    tal::Task<void> erasing = memory_->erase(given);

    co_await std::move(erasing);
}

// Watches the trash of the memory, unless the files are `unwatched`.
tal::Task<tal::fs::Watch> Slow::watch_trash() {
    if (unwatched) co_return tal::fs::Watch{};

    co_return co_await memory_->watch_trash();
}

// The answer of the script to `one`: the first line whose piece the address holds, a line used up
// after its times; the requests kept, held while the web is held (`hold`) until released. An
// address no line has is a network that is not there.
tal::Task<tal::net::Response> ScriptedWeb::fetched(tal::net::Request one) {
    asked.push_back(one);

    if (held_) {
        tal::Pending<void> gate;

        gates_.push_back(gate);

        tal::Task<void> waited = gate.task();

        co_await std::move(waited);
    }

    const std::string address = one.url.text();

    for (Line& line : script) {
        if (address.find(line.piece) == std::string::npos || line.times == 0) continue;

        if (line.times > 0) --line.times;

        tal::net::Response made;

        made.status = line.status;
        made.body = tal::bytes(line.body);
        made.headers = line.headers;
        made.url = one.url;

        co_return made;
    }

    throw tal::Trouble{tal::Kind::broken, "no network", one.url.host};
}

// Lets every question held so far go on, and stops holding the next ones.
void ScriptedWeb::release() {
    held_ = false;

    std::vector<tal::Pending<void>> open = std::move(gates_);

    gates_.clear();

    for (tal::Pending<void>& one : open) one.settle();
}

// A disk in memory with the folders a home has, its files reached through `slow` or `memory`, the
// store of keys in memory too (`secrets`) and a web of a script (`web`, with no network until it is
// given lines), all the defaults of their ports.
Desk::Desk() {
    tal::defaults().set<tal::fs::Files>(memory);
    tal::defaults().set<tal::Secrets>(secrets);
    tal::defaults().set<twa::Web>(web);
    tal::defaults().set<tal::Processes>(processes);
    make_folder("/home");
}

// The work still on its way ends first: the loop turns until it waited a while with nothing to do,
// so that no work of the pool comes back to a loop that is gone (an Info reads its files in the
// background). Then the default files, secrets, web and processes are again what they were before
// the desk, so that nothing of a trial reaches the disk, the store of keys, the network or the
// programs of the machine.
Desk::~Desk() {
    while (loop.turn(std::chrono::steady_clock::now() + std::chrono::milliseconds{50})) {
    }

    if (before != nullptr) tal::defaults().set<tal::fs::Files>(before);
    else tal::defaults().clear<tal::fs::Files>();

    if (secrets_before != nullptr) tal::defaults().set<tal::Secrets>(secrets_before);
    else tal::defaults().clear<tal::Secrets>();

    if (web_before != nullptr) tal::defaults().set<twa::Web>(web_before);
    else tal::defaults().clear<twa::Web>();

    if (processes_before != nullptr) tal::defaults().set<tal::Processes>(processes_before);
    else tal::defaults().clear<tal::Processes>();
}

// Makes the folder `where`.
void Desk::make_folder(std::string_view where) { tal::wait(loop, memory->make(tal::Path{where})); }

// Writes `text` as the file `where`.
void Desk::write_file(std::string_view where, std::string_view text) { tal::wait(loop, memory->write(tal::Path{where}, tal::bytes(text))); }

// Removes `where`, a folder with all it holds.
void Desk::remove(std::string_view where) { tal::wait(loop, memory->remove(tal::Path{where}, tal::fs::Removing{false, true})); }

namespace {

// The file of twa's settings in the memory of a desk.
constexpr std::string_view settings_file = "/settings/twa/settings.json";

// Makes the folders of the settings file in the memory of `desk`, when they are not there.
void make_settings_folders(Desk& desk) {
    for (const std::string_view folder : {"/settings", "/settings/twa"}) {
        try {
            desk.make_folder(folder);
        } catch (const tal::Trouble&) {
        }
    }
}

}

// twa's settings as the program has them, with the file in the memory of `desk` (the default files
// while it lives) holding `text` first when it is given (the file there as it is otherwise), read.
std::shared_ptr<tal::Settings> settings_of(Desk& desk, std::optional<std::string_view> text) {
    if (text) {
        make_settings_folders(desk);
        desk.write_file(settings_file, *text);
    }

    auto made = std::make_shared<tal::Settings>(twa::preset::builtin(), tal::Path{settings_file});

    tal::wait(desk.loop, made->read());

    return made;
}

// Writes `settings` to their file in the memory of `desk`, and gives the file's text.
std::string keep_settings(Desk& desk, const tal::Settings& settings) {
    make_settings_folders(desk);
    tal::wait(desk.loop, settings.write());

    return tal::text::of(tal::wait(desk.loop, desk.memory->read(tal::Path{settings_file})).value());
}

// The connections set (`connected`).
tal::Task<std::vector<tal::fs::Connection>> Slow::connections() { co_return connected; }

// The folder of the memory that holds the share `one` (`shared`, by "server/name" in lowercase),
// with its rest; missing for a share not there, denied for one locked until a login lets it in.
tal::Task<tal::Path> Slow::reach(tal::fs::Share one) {
    const std::string key = tal::text::lowered(one.server + "/" + one.name);
    const auto found = shared.find(key);

    if (found == shared.end()) throw tal::Trouble{tal::Kind::missing, "No such share.", key};

    if (locked.contains(key)) throw tal::Trouble{tal::Kind::denied, "A login is wanted.", key};

    tal::Path made{found->second};

    if (!one.rest.empty()) made = made / one.rest;

    co_return made;
}

// The system's window asked (`prompted`, `prompted_again` for another login): when it `admits`, the
// share is let in and reached; else denied. A system `windowless` has no window for another login.
tal::Task<tal::Path> Slow::connect(tal::fs::Share one, bool again) {
    ++prompted;

    if (again) ++prompted_again;

    const std::string key = tal::text::lowered(one.server + "/" + one.name);

    if (again && windowless) throw tal::Trouble{tal::Kind::unsupported, "No window for another login.", key};

    if (!admits) throw tal::Trouble{tal::Kind::denied, "The login was wrong.", key};

    locked.erase(key);

    tal::Task<tal::Path> reaching = reach(std::move(one));

    co_return co_await std::move(reaching);
}

// A login given (`logged`, `remembered`): the one the share wants (`login`, as "user:password")
// lets it in and reaches it; another is denied.
tal::Task<tal::Path> Slow::connect(tal::fs::Share one, std::string user, std::string password, bool remember) {
    ++logged;
    remembered = remember;

    const std::string key = tal::text::lowered(one.server + "/" + one.name);

    if (user + ":" + password != login) throw tal::Trouble{tal::Kind::denied, "The login was wrong.", key};

    locked.erase(key);

    tal::Task<tal::Path> reaching = reach(std::move(one));

    co_return co_await std::move(reaching);
}

// The names of the shares of the server of `server` (`shared`), sorted; a server `silent` does not
// answer (broken).
tal::Task<std::vector<std::string>> Slow::shares(tal::fs::Share server) {
    if (silent.contains(tal::text::lowered(server.server))) throw tal::Trouble{tal::Kind::broken, "The server does not answer.", server.server};

    const std::string start = tal::text::lowered(server.server) + "/";
    std::vector<std::string> made;

    for (const auto& [key, folder] : shared)
        if (key.starts_with(start)) made.push_back(key.substr(start.size()));

    co_return made;
}

namespace {

// a.mkv, 2834 bytes, written by ffmpeg: two seconds of FFV1, two FLAC sounds, Polish and English,
// SubRip in Polish, the title "Stary" and two chapters.
constexpr std::string_view ffmpeg_film =
"1a45dfa3a34286810142f7810142f2810442f381084282886d6174726f736b6142878104428581021853806701000000"
    "00000ade114d9b74cfbf84c420da3a4dbb8b53ab841549a96653ac81a14dbb8b53ab841654ae6b53ac81d44dbb8c53ab"
    "841043a77053ac8202944dbb8c53ab841254c36753ac8202ef4dbb8c53ab841c53bb6b53ac820ab1ec01000000000000"
    "440000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000001549a966aebf84ea34ca032ad7b1830f42407ba98553746172794d"
    "80844c6176665741844c617666448988409f4000000000001654ae6b41babf84b096b4a5ae0100000000000087d78101"
    "73c58800000000000000019c810022b59c83756e6488810083810123e383843b9aca00868f565f4d532f5646572f464f"
    "55524343e094b08110ba81109a810255b08855b1810055b9810255ee8100ec0100000000000002000063a2a828000000"
    "100000001000000001001800464656310003000000000000000000000000000000000000ae0100000000000070d78102"
    "73c58800000000000000029c8100536e864c656b746f7222b59c83706f6c8686415f464c4143838102e1919f8101b588"
    "40bf4000000000006264811055ee810063a2aa664c6143800000220240024000000b00000d01f400f000003e8022054b"
    "0f4ee3aba7e05490fd09d5799dae010000000000006ad7810373c58800000000000000039c810022b59c83656e678881"
    "008686415f464c4143838102e1919f8101b58840bf4000000000006264811055ee810063a2aa664c6143800000220240"
    "024000000b00000d01f400f000003e8022054b0f4ee3aba7e05490fd09d5799dae010000000000002fd7810473c58800"
    "000000000000049c810022b59c83706f6c888100868b535f544558542f5554463883811155ee81001043a770d6bf84b3"
    "2f026445b9010000000000004645db8101b69f73c4810191810092843b9aca00809085885069657277737a79437c8375"
    "6e64b69f73c4810291843b9aca00928477359400808d85854472756769437c83756e641254c367413dbf847031669273"
    "73cb63c08b63c588000000000000000167c89645a387454e434f4445524487894c617663206666763167c8a145a38844"
    "55524154494f4e44879330303a30303a30322e303030303030303030007373cb63c08b63c588000000000000000267c8"
    "9645a387454e434f4445524487894c61766320666c616367c8a145a3884455524154494f4e44879330303a30303a3032"
    "2e303030303030303030007373cb63c08b63c588000000000000000367c89645a387454e434f4445524487894c617663"
    "20666c616367c8a145a3884455524154494f4e44879330303a30303a30322e303030303030303030007373ca63c08b63"
    "c588000000000000000467c89545a387454e434f4445524487884c6176632073727467c8a145a3884455524154494f4e"
    "44879330303a30303a30312e303030303030303030001f43b6754679bf84ffbf70f7e78100a3417481000080e4640b3e"
    "9d687384fea8e5a7e1e82942264cc00071800075847d180f22bd477892498000fa73f7286c003e7c7ea3f90cb08007c7"
    "1fa871e180f5e0003ce0003d241481a0f307912a0007cb9efdbd5d72000f4404383141141100fe2075ef7fca60d3f140"
    "00f490e18e31c628c51000fa0007cfcae96fe1000f90001d218b0c5862c32432430003e5c92432431c31c31c31c31fa8"
    "e31c638c508a11422f5142284508a1284a12fca128461184611847f1846118461184611fc611846118462311e0007300"
    "08a708000940006a0038002140078000550001a0884c4bb3b03b60005a8001c8003e50003a8002d0003e4229f8000e70"
    "784fcbc03f0000b5000990002c8001ee210000ce1c30005a0005d040000791fc003e50e414924a42aaa494cbc98c1ad6"
    "87f5dbea03e000550140070003ac000428000940018a207400720c00042800096000b50005a8001cc07a0c83c0016a7e"
    "7c000f8c90003e700f4000b50005cf000da45a1f07e3f0002d45ec50a38f82000080fff8240800ca000000ce76a38f83"
    "000080fff8240800ca000000ce76a08da18784000000416c619b8203e8a38f82004880fff8240801cd000000a20ea38f"
    "83004880fff8240801cd000000a20ea38f82009080fff8240802c40000001686a38f83009080fff8240802c400000016"
    "86a38f8200d880fff8240803c30000007afea38f8300d880fff8240803c30000007afea38f82012080fff8240804d600"
    "0000ff93a38f83012080fff8240804d6000000ff93a38f82016880fff8240805d100000093eba38f83016880fff82408"
    "05d100000093eba38f8201b080fff8240806d80000002763a38f8301b080fff8240806d80000002763a38f8201f880ff"
    "f8240807df0000004b1ba38f8301f880fff8240807df0000004b1ba38f82024080fff8240808f2000000adbca38f8302"
    "4080fff8240808f2000000adbca38f82028880fff8240809f5000000c1c4a38f83028880fff8240809f5000000c1c4a3"
    "8f8202d080fff824080afc000000754ca38f8302d080fff824080afc000000754ca38f82031880fff824080bfb000000"
    "1934a38f83031880fff824080bfb0000001934a38f82036080fff824080cee0000009c59a38f83036080fff824080cee"
    "0000009c59a38f8203a880fff824080de9000000f021a38f8303a880fff824080de9000000f021a3412b8103e80000cf"
    "511f22bd471e24bb4b749a4d813e5cf7458b164448910079e3dd1f08f2e380ed8f7499b24074f0001e320fff09c27cc4"
    "e1ca1c39f7e5be8ffd90007afe46719c67100078c85d5fbbaa6257ca8021ab1ac6b1ac6b1000f88fcf2f5dfc2001f27d"
    "8de378de378de33f7c778de378de378de36f3b46d1b46d1b46d1b79da368da368da368d7ceb1ac6b1ac6b1ac6be758d6"
    "358d6358d635f3ac6b1ac6b1ac691a7000b88002917f48d866815008196ec5f31362a80f44b97f93b628002c97f06851"
    "0000d0085847b5f8400169f6f657725e30c0016c6220784002e6bd9939066ba930666cd741bfa60cce0017288001ce02"
    "274000e90003d210003ac000529d7d8503d92e41f4bc9131e2907c410003a8002d6100059994f934a001f38682003863"
    "bd4307e410a38f8203f080fff824080ee000000044a9a38f8303f080fff824080ee000000044a9a38f82043880fff824"
    "080fe700000028d1a38f83043880fff824080fe700000028d1a38f82048080fff8240810ba00000009e2a38f83048080"
    "fff8240810ba00000009e2a38f8204c880fff8240811bd000000659aa38f8304c880fff8240811bd000000659aa38f82"
    "051080fff8240812b4000000d112a38f83051080fff8240812b4000000d112a38f82055880fff8240813b3000000bd6a"
    "a38f83055880fff8240813b3000000bd6aa38f8205a080fff8240814a60000003807a38f8305a080fff8240814a60000"
    "003807a38f8205e880fff8240815a1000000547fa38f8305e880fff8240815a1000000547fa38f82063080fff8240816"
    "a8000000e0f7a38f83063080fff8240816a8000000e0f7a38f82067880fff8240817af0000008c8fa38f83067880fff8"
    "240817af0000008c8fa38f8206c080fff8240818820000006a28a38f8306c080fff8240818820000006a28a38f820708"
    "80fff8240819850000000650a38f83070880fff8240819850000000650a38f82075080fff824081a8c000000b2d8a38f"
    "83075080fff824081a8c000000b2d8a39182079880fff874081b01bffa0000007748a39183079880fff874081b01bffa"
    "00000077481c53bb6ba8bf8416a58244bba0b38100b78af78101f1820432f08109b78ff78104f1820432f08201a2b282"
    "03e8";

// Bytes from a string of lower-case hexadecimal digits.
std::string lump(std::string_view hex) {
    std::string made;

    const auto value = [](char one) -> int { return one <= '9' ? one - '0' : one - 'a' + 10; };

    for (std::size_t at = 0; at + 1 < hex.size(); at += 2) made.push_back(static_cast<char>(value(hex[at]) * 16 + value(hex[at + 1])));

    return made;
}

}

// The film of ffmpeg (`ffmpeg_film`) as bytes.
std::string film_mkv() { return lump(ffmpeg_film); }

// An MP3 of an ID3v2.4 tag holding the text `frames` (UTF-8; a UFID frame as it is, owner and
// identifier, for it has no encoding), each size in seven bits a byte, then bytes standing for the
// sound.
std::string mp3(const std::vector<std::pair<std::string, std::string>>& frames) {
    const auto synchsafe = [](std::size_t size) {
        std::string made(4, '\0');

        for (std::size_t at = 0; at < 4; ++at) made[3 - at] = static_cast<char>((size >> (7 * at)) & 0x7F);

        return made;
    };
    std::string body;

    for (const auto& [id, text] : frames)
        body += id == "UFID" ? id + synchsafe(text.size()) + std::string(2, '\0') + text : id + synchsafe(text.size() + 1) + std::string(2, '\0') + '\x03' + text;

    return std::string{"ID3\x04\x00\x00", 6} + synchsafe(body.size()) + body + std::string(64, 'm');
}

// An MP3 of the tag of `frames` (`mp3`) lasting `length`: its sound two frames of MPEG-1 layer III
// at 128 kb/s and 44.1 kHz, the first a Xing header that counts the frames of the whole length
// (1152 samples each), the second one that follows it, as a reader wants.
std::string mp3(const std::vector<std::pair<std::string, std::string>>& frames, std::chrono::milliseconds length) {
    constexpr std::size_t frame = 417;
    const std::string tagged = mp3(frames);
    const std::string tag = tagged.substr(0, tagged.size() - 64);
    const auto counted = static_cast<std::uint32_t>((length.count() * 44100 + 1152 * 500) / (1152 * 1000));
    const auto big = [](std::uint32_t value) {
        std::string made(4, '\0');

        for (std::size_t at = 0; at < 4; ++at) made[3 - at] = static_cast<char>((value >> (8 * at)) & 0xFF);

        return made;
    };
    std::string first = std::string{"\xFF\xFB\x90\x00", 4} + std::string(32, '\0') + "Xing" + big(3) + big(counted) + big(static_cast<std::uint32_t>(counted * frame));

    first.resize(frame, '\0');

    std::string second = std::string{"\xFF\xFB\x90\x00", 4};

    second.resize(frame, '\0');

    return tag + first + second;
}

// Where the cell at the top left of `one`, laid out, stands on the screen: its place within each
// node above it added up.
tal::Spot spot_of(const tal::Node& one) {
    tal::Spot at = one.area().at;

    for (const tal::Node* above = one.parent(); above != nullptr; above = above->parent()) at = tal::Spot{at.x + above->area().at.x, at.y + above->area().at.y};

    return at;
}

// Whether `text` starts with a frame of the spinner.
bool spinner_first(std::string_view text) {
    for (std::size_t tick = 0; tick < 10; ++tick)
        if (text.starts_with(twa::spinner_frame(tick))) return true;

    return false;
}

// The button inside `within` whose action says `said`, or none.
const tal::Button* button_said(const tal::Node& within, const std::string& said) {
    for (const tal::Node& one : within.children()) {
        if (const auto* button = dynamic_cast<const tal::Button*>(&one); button != nullptr && button->action().text() == said) return button;

        if (const tal::Button* inside = button_said(one, said)) return inside;
    }

    return nullptr;
}

// The letter of the command `id` in the menu of an entry under the right button (of a folder, with
// `folder`, which has no "Open with" but "Folder sizes" after "Properties"; a file has "Edit" after
// "Open with"), its positions in the order the screen gives them (the strip of icons has no
// letters), each the first letter free (`lettered`); 0 for none.
char32_t menu_letter(std::string_view id, bool folder) {
    namespace said = twa::said::commands;

    std::vector<std::pair<std::string_view, std::string>> positions{{"open", said::open()},       {"open-in", said::open_in()},       {"open-with", said::open_with()},
                                                                     {"preview", said::preview()}, {"properties", said::properties()},
                                                                     {"pack", said::pack()}, {"folder-new", said::folder_new()}, {"copy-path", said::copy_path()},
                                                                     {"copy-name", said::copy_name()},     {"erase", said::erase()},
                                                                     {"select-shown", said::select_shown()}, {"unselect-shown", said::unselect_shown()}, {"select-invert", said::select_invert()}};

    if (folder) {
        std::erase_if(positions, [](const auto& one) { return one.first == "open-with"; });
        positions.insert(positions.begin() + 4, {"folder-sizes", said::folder_sizes()});
    } else {
        positions.insert(positions.begin() + 3, {"edit", said::edit()});
    }

    std::vector<std::string> texts;

    for (const auto& one : positions) texts.push_back(one.second);

    const std::vector<std::optional<char32_t>> letters = lettered(texts);

    for (std::size_t at = 0; at < positions.size(); ++at)
        if (positions[at].first == id) return letters[at].value_or(0);

    return 0;
}

// What the document writes by the pointer while `carried` is over a place that sends it to `where`.
std::string toward(const std::string& carried, const std::string& where) { return carried + " → " + where; }

// `said` by the pointer while that place opens after a wait.
std::string held(const std::string& said) { return said + " ⧗"; }

}
