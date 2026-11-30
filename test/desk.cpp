#include "desk.hpp"

#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>

#include "tal/executor.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "preset.hpp"

namespace twa::trial {

// Lets every list held so far go on, and stops holding the next ones.
void Slow::release() {
    held_ = false;

    std::vector<tal::Pending<void>> open = std::move(gates_);

    gates_.clear();

    for (tal::Pending<void>& one : open) one.settle();
}

// The entries of `folder` from the disk in memory, once released while lists are held, each named
// in `sizes` of that size (as some disks give folders sizes of their own), without rights when
// `rightless`.
tal::Task<std::vector<tal::fs::Entry>> Slow::list(const tal::Path& folder) {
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

    for (tal::fs::Entry& one : made)
        if (const auto size = sizes.find(std::string{one.where.name()}); size != sizes.end()) one.size = size->second;

    if (rightless)
        for (tal::fs::Entry& one : made) one.rights.reset();

    co_return made;
}

// Waits until released, counted among those waiting.
tal::Task<void> Slow::gated() {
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
            tal::Task<void> waited = slow_.gated();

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

// The bytes `part` of `file` of the disk in memory, after `late`.
tal::Task<tal::Bytes> Slow::read(const tal::Path& file, tal::fs::Range part) {
    const tal::Path wanted = file;

    if (late.count() > 0) co_await tal::after(late);

    tal::Task<tal::Bytes> reading = memory_->read(wanted, part);

    co_return co_await std::move(reading);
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
tal::Task<void> Slow::stalling() {
    if (!frozen_) co_return;

    tal::Pending<void> dam;

    dams_.push_back(dam);
    ++stalled_;

    tal::Task<void> waited = dam.task();

    co_await std::move(waited);
    --stalled_;
}

// Every entry below `folder` on the disk in memory, each named in `sizes` of that size.
tal::Task<std::vector<tal::fs::Entry>> Slow::walk(const tal::Path& folder) {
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
tal::Task<tal::fs::Entry> Slow::look(const tal::Path& one) {
    const tal::Path wanted = one;
    if (late.count() > 0) co_await tal::after(late);

    tal::Task<tal::fs::Entry> looking = memory_->look(wanted);
    tal::fs::Entry made = co_await std::move(looking);

    if (rightless) made.rights.reset();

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

// The volume of `one`: the root named in `roots` for the longest folder there that holds it, or
// else that of the disk in memory; with `volumes_held`, once thawed.
tal::Task<tal::fs::Volume> Slow::volume(const tal::Path& one) {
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

    tal::Task<tal::fs::Volume> asking = memory_->volume(asked);
    tal::fs::Volume made = co_await std::move(asking);

    if (!root.empty()) made.where = tal::Path{root};

    made.remote = made.remote || remote;

    co_return made;
}

// Moves `from` to `to` on the disk in memory, once thawed while frozen.
tal::Task<void> Slow::move(const tal::Path& from, const tal::Path& to, tal::fs::Conflict how) {
    const tal::Path source = from;
    const tal::Path target = to;
    tal::Task<void> waited = stalling();

    co_await std::move(waited);

    tal::Task<void> moving = memory_->move(source, target, how);

    co_await std::move(moving);
}

// Copies `from` to `to` on the disk in memory, once thawed while frozen.
tal::Task<void> Slow::copy(const tal::Path& from, const tal::Path& to, tal::fs::Copying how) {
    const tal::Path source = from;
    const tal::Path target = to;
    tal::Task<void> waited = stalling();

    co_await std::move(waited);

    tal::Task<void> copying = memory_->copy(source, target, how);

    co_await std::move(copying);
}

// Writes `file` on the disk in memory, once thawed while frozen.
tal::Task<void> Slow::write(const tal::Path& file, tal::Bytes what, tal::fs::Writing how) {
    const tal::Path into = file;
    tal::Bytes kept = std::move(what);
    tal::Task<void> waited = stalling();

    co_await std::move(waited);

    tal::Task<void> writing = memory_->write(into, std::move(kept), how);

    co_await std::move(writing);
}

// Removes `what` from the disk in memory, once thawed while frozen; with `trashless`, a removal
// into the trash is refused as where a medium has none.
tal::Task<void> Slow::remove(const tal::Path& what, tal::fs::Removing how) {
    const tal::Path gone = what;
    tal::Task<void> waited = stalling();

    co_await std::move(waited);

    if (trashless && how.trash) throw tal::Trouble{tal::Kind::unsupported, "There is no trash here.", gone.text()};

    tal::Task<void> removing = memory_->remove(gone, how);

    co_await std::move(removing);
}

// Throws `what` into the trash of the memory, telling where it went, once thawed while frozen; with
// `trashless` refused as where a medium has none.
tal::Task<tal::fs::Trashed> Slow::trash(const tal::Path& what) {
    const tal::Path gone = what;
    tal::Task<void> waited = stalling();

    co_await std::move(waited);

    if (trashless) throw tal::Trouble{tal::Kind::unsupported, "There is no trash here.", gone.text()};

    tal::Task<tal::fs::Trashed> throwing = memory_->trash(gone);

    co_return co_await std::move(throwing);
}

// Gives an entry back from the trash of the memory, once thawed while frozen.
tal::Task<void> Slow::restore(const tal::fs::Trashed& one, tal::fs::Conflict how) {
    const tal::fs::Trashed given = one;
    tal::Task<void> waited = stalling();

    co_await std::move(waited);

    tal::Task<void> restoring = memory_->restore(given, how);

    co_await std::move(restoring);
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
    folder("/home");
}

// The work still on its way ends first: the loop turns until it waited a while with nothing to do,
// so that no work of the pool comes back to a loop that is gone (an Info reads its files in the
// background). Then the default files, secrets and web are again what they were before the desk,
// so that nothing of a trial reaches the disk, the store of keys or the network of the machine.
Desk::~Desk() {
    while (loop.turn(std::chrono::steady_clock::now() + std::chrono::milliseconds{50})) {
    }

    if (before != nullptr) tal::defaults().set<tal::fs::Files>(before);
    else tal::defaults().clear<tal::fs::Files>();

    if (secrets_before != nullptr) tal::defaults().set<tal::Secrets>(secrets_before);
    else tal::defaults().clear<tal::Secrets>();

    if (web_before != nullptr) tal::defaults().set<twa::Web>(web_before);
    else tal::defaults().clear<twa::Web>();
}

// Makes the folder `where`.
void Desk::folder(std::string_view where) { tal::wait(loop, memory->make(tal::Path{where})); }

// Writes `text` as the file `where`.
void Desk::file(std::string_view where, std::string_view text) { tal::wait(loop, memory->write(tal::Path{where}, tal::bytes(text))); }

// Removes `where`, a folder with all it holds.
void Desk::gone(std::string_view where) { tal::wait(loop, memory->remove(tal::Path{where}, tal::fs::Removing{false, true})); }

namespace {

// The file of twa's settings in the memory of a desk.
constexpr std::string_view settings_file = "/settings/twa/settings.json";

// Makes the folders of the settings file in the memory of `desk`, when they are not there.
void placed(Desk& desk) {
    for (const std::string_view folder : {"/settings", "/settings/twa"}) {
        try {
            desk.folder(folder);
        } catch (const tal::Trouble&) {
        }
    }
}

}

// twa's settings as the program has them, with the file in the memory of `desk` (the default files
// while it lives) holding `text` first when it is given (the file there as it is otherwise), read.
std::shared_ptr<tal::Settings> settings_of(Desk& desk, std::optional<std::string_view> text) {
    if (text) {
        placed(desk);
        desk.file(settings_file, *text);
    }

    auto made = std::make_shared<tal::Settings>(twa::preset::builtin(), tal::Path{settings_file});

    tal::wait(desk.loop, made->read());

    return made;
}

// Writes `settings` to their file in the memory of `desk`, and gives the file's text.
std::string kept(Desk& desk, const tal::Settings& settings) {
    placed(desk);
    tal::wait(desk.loop, settings.write());

    return tal::text::of(tal::wait(desk.loop, desk.memory->read(tal::Path{settings_file})));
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

// An MP3 of an ID3v2.4 tag holding the text `frames` (UTF-8), each size in seven bits a byte, then
// bytes standing for the sound.
std::string mp3(const std::vector<std::pair<std::string, std::string>>& frames) {
    const auto synchsafe = [](std::size_t size) {
        std::string made(4, '\0');

        for (std::size_t at = 0; at < 4; ++at) made[3 - at] = static_cast<char>((size >> (7 * at)) & 0x7F);

        return made;
    };
    std::string body;

    for (const auto& [id, text] : frames) body += id + synchsafe(text.size() + 1) + std::string(2, '\0') + '\x03' + text;

    return std::string{"ID3\x04\x00\x00", 6} + synchsafe(body.size()) + body + std::string(64, 'm');
}

}
