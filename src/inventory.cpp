#include "inventory.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <iterator>
#include <map>
#include <string>
#include <utility>

#include "clocks.hpp"
#include "den.hpp"
#include "journal.hpp"
#include "pathtree.hpp"

// The inventory of a library: every file and folder with its size and change time, as twa last saw
// them, together with the entries whose work that picture already holds. Changes made outside twa
// are the difference between the picture and the disk, without the places that twa's own entries
// touched and the picture does not hold yet.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

constexpr int version = 1;

// The piece for an entry of a walk or a single look, relative to the root; nothing for what the
// inventory does not hold (links, devices, the twa directory, anything outside the root).
std::optional<Piece> piece_of(const stdfs::path& root, const talcite::fs::Entry& one) {
    if (one.kind != talcite::fs::Kind::file && one.kind != talcite::fs::Kind::folder) return std::nullopt;

    const stdfs::path at = relative_to(root, one.where);

    if (at.empty() || at == "." || inside_den(at)) return std::nullopt;

    const bool folder = one.kind == talcite::fs::Kind::folder;

    return Piece{at, folder ? 0 : one.size, one.modified, folder};
}

}

// Whether the entry with this number is part of the picture.
bool Applied::contains(std::uint64_t number) const { return number <= upto || also.contains(number); }

// Marks an entry as part of the picture. The numbers right after `upto` fold into it, so the list
// holds only those beyond a gap.
void Applied::add(std::uint64_t number) {
    if (number > upto) also.insert(number);

    while (also.contains(upto + 1)) {
        also.erase(upto + 1);
        ++upto;
    }

    also.erase(also.begin(), also.upper_bound(upto));
}

// The places that twa touched, kept out of a comparison: each of them with everything under it, and
// every folder above one of them. A folder above only appears or vanishes as a single piece (a
// move into a new folder creates it, a folder emptied into the trash goes), so what else lies in it
// still counts.
Spared::Spared(const std::vector<stdfs::path>& touched) {
    for (const stdfs::path& one : touched) {
        touched_.insert(one);

        for (stdfs::path up = one.parent_path(); !up.empty(); up = up.parent_path()) above_.insert(up);
    }
}

// Whether a piece at this place stays out of the comparison.
bool Spared::operator()(const stdfs::path& at) const {
    if (above_.contains(at)) return true;

    for (stdfs::path up = at; !up.empty(); up = up.parent_path())
        if (touched_.contains(up)) return true;

    return false;
}

// The inventory from a reading of the whole library: files and directories, without `.twa`, sorted
// by path. Size and change time are enough: hashing ten gigabytes of video would take minutes and
// detect the same things a person can do to a file outside twa.
Inventory counted(const stdfs::path& root, const std::vector<talcite::fs::Entry>& found) {
    Inventory made;

    for (const talcite::fs::Entry& one : found)
        if (std::optional<Piece> got = piece_of(root, one)) made.push_back(std::move(*got));

    std::sort(made.begin(), made.end(), [](const Piece& one, const Piece& two) { return one.at < two.at; });

    return made;
}

// The inventory as JSON: every piece with its path, size, change time and whether it is a
// directory, and the entries the picture holds.
talcite::json::Value written(const Image& one) {
    Array pieces;

    for (const Piece& piece : one.pieces)
        pieces.push_back(talcite::json::Value{Object{
            {"at", talcite::json::Value{spelled(piece.at)}},
            {"size", talcite::json::Value{static_cast<std::int64_t>(piece.size)}},
            {"changed", talcite::json::Value{static_cast<std::int64_t>(piece.changed.time_since_epoch().count())}},
            {"folder", talcite::json::Value{piece.folder}},
        }});

    Object made{{"version", talcite::json::Value{version}}, {"pieces", talcite::json::Value{std::move(pieces)}}};

    if (one.applied) {
        Array also;

        for (const std::uint64_t number : one.applied->also) also.push_back(talcite::json::Value{static_cast<std::int64_t>(number)});

        made.push_back({"applied", talcite::json::Value{Object{{"upto", talcite::json::Value{static_cast<std::int64_t>(one.applied->upto)}},
                                                {"also", talcite::json::Value{std::move(also)}}}}});
    }

    return talcite::json::Value{std::move(made)};
}

// Reads an inventory back; any incomplete piece makes the whole inventory unreadable. An inventory
// without the entries it holds was written before they were kept; the caller decides what it held.
std::optional<Image> read_image(const talcite::json::Value& one) {
    const talcite::json::Value* pieces = talcite::json::member(one, "pieces");

    if (pieces == nullptr || pieces->array() == nullptr) return std::nullopt;

    Image made;

    for (const talcite::json::Value& piece : *pieces->array()) {
        const std::string* at = member_text(piece, "at");
        const std::optional<std::int64_t> size = number_of(piece, "size");
        const std::optional<std::int64_t> changed = number_of(piece, "changed");

        if (at == nullptr || !size || !changed || *size < 0) return std::nullopt;

        made.pieces.push_back(Piece{unspelled(*at), static_cast<std::uintmax_t>(*size),
                                    std::chrono::sys_seconds{std::chrono::seconds{*changed}}, flag_of(piece, "folder")});
    }

    std::sort(made.pieces.begin(), made.pieces.end(), [](const Piece& a, const Piece& b) { return a.at < b.at; });

    if (const talcite::json::Value* applied = talcite::json::member(one, "applied"); applied != nullptr) {
        const std::optional<std::int64_t> upto = number_of(*applied, "upto");
        const talcite::json::Value* also = talcite::json::member(*applied, "also");

        if (!upto || *upto < 0 || also == nullptr || also->array() == nullptr) return std::nullopt;

        Applied told;
        told.upto = static_cast<std::uint64_t>(*upto);

        for (const talcite::json::Value& number : *also->array()) {
            if (number.integer() == nullptr || *number.integer() <= 0) return std::nullopt;

            told.add(static_cast<std::uint64_t>(*number.integer()));
        }

        made.applied = std::move(told);
    }

    return made;
}

// The difference between two inventories, both sorted by path, without the spared places. A
// directory only appears or vanishes: its change time moves with every file inside, so a "changed
// directory" would only echo changes already visible on the files.
std::vector<Step> compared(const Inventory& was, const Inventory& now, const Spared& spared) {
    std::vector<Step> made;

    std::size_t one = 0;
    std::size_t two = 0;

    while (one < was.size() || two < now.size()) {
        if (two == now.size() || (one < was.size() && was[one].at < now[two].at)) {
            if (!spared(was[one].at)) made.push_back(Seen{Noticed::vanished, was[one].at});

            ++one;
        } else if (one == was.size() || now[two].at < was[one].at) {
            if (!spared(now[two].at)) made.push_back(Seen{Noticed::appeared, now[two].at});

            ++two;
        } else {
            const Piece& before = was[one];
            const Piece& after = now[two];

            ++one;
            ++two;

            if (spared(after.at)) continue;

            if (before.folder != after.folder) {
                made.push_back(Seen{Noticed::vanished, before.at});
                made.push_back(Seen{Noticed::appeared, after.at});
            } else if (!after.folder && (before.size != after.size || !simultaneous(before.changed, after.changed))) {
                made.push_back(Seen{Noticed::altered, after.at});
            }
        }
    }

    return made;
}

// The picture with the touched places read again from the disk, instead of walking the whole
// library a second time: each place loses what the picture held under it and gets what lies there
// now, a folder with everything inside. A place nested in another touched one is read with it. The
// folders above a touched place come and go with it. What cannot be read counts as gone, as in a
// walk of the whole library.
talcite::Promise<Inventory> refreshed(stdfs::path root, Inventory image, std::vector<stdfs::path> touched) {
    std::map<stdfs::path, Piece> pieces;

    for (Piece& one : image) {
        stdfs::path at = one.at;

        pieces.emplace(std::move(at), std::move(one));
    }

    std::sort(touched.begin(), touched.end());

    std::vector<stdfs::path> places;

    for (const stdfs::path& one : touched)
        if (places.empty() || !tree::spelled_within(one, places.back())) places.push_back(one);

    std::set<stdfs::path> above;

    for (const stdfs::path& one : places)
        for (stdfs::path up = one.parent_path(); !up.empty(); up = up.parent_path()) above.insert(up);

    for (const stdfs::path& place : places) {
        tree::erase_under(pieces, place);

        talcite::fs::Entry told;

        try {
            told = co_await talcite::fs::entry(root / place);
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
            continue;
        }

        const std::optional<Piece> got = piece_of(root, told);

        if (!got) continue;

        pieces.insert_or_assign(got->at, *got);

        if (!got->folder) continue;

        std::vector<talcite::fs::Entry> inner;

        try {
            inner = co_await talcite::fs::walk(root / place);
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
        }

        for (const talcite::fs::Entry& one : inner)
            if (std::optional<Piece> each = piece_of(root, one)) pieces.insert_or_assign(each->at, std::move(*each));
    }

    for (auto up = above.rbegin(); up != above.rend(); ++up) {
        talcite::fs::Entry told;

        try {
            told = co_await talcite::fs::entry(root / *up);
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
        }

        if (told.kind == talcite::fs::Kind::folder) {
            if (!pieces.contains(*up)) pieces.emplace(*up, Piece{*up, 0, told.modified, true});

            continue;
        }

        tree::erase_under(pieces, *up);
    }

    Inventory made;

    made.reserve(pieces.size());

    for (auto& [at, piece] : pieces) made.push_back(std::move(piece));

    co_return made;
}

}
