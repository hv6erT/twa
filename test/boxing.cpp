#include "twa/box.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/random.hpp"
#include "twa/codecs.hpp"
#include "twa/fetch.hpp"
#include "twa/friend.hpp"
#include "twa/invitation.hpp"
#include "twa/mailbox.hpp"
#include "twa/visit.hpp"

#include "giving.hpp"
#include "keeping.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

// Mailboxes with friends: the core without the network (a mailbox, its record on disk, the staging
// area, a fetch of chosen files with its record) and two daemons on the loopback: proposal,
// agreement, the mailbox's forest, fetching, the news notice, closing and refusals.

namespace {

namespace stdfs = std::filesystem;

using namespace sharing;
using namespace twa::share;
using namespace std::chrono_literals;

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

// A daemon with its state under `root`, serving on loopback with a short wait.
Giving both(const stdfs::path& root) { return Giving{root, Arranged{0, std::nullopt, nullptr, 300ms, true}}; }

// Polls the condition every 20 ms until it holds or `times` patiences pass; true if it held.
bool eventually(const std::function<bool()>& holds, int times = 3) {
    const auto until = std::chrono::steady_clock::now() + patience * times;

    while (!holds()) {
        if (std::chrono::steady_clock::now() >= until) return false;

        std::this_thread::sleep_for(20ms);
    }

    return true;
}

// The array in the given field of the daemon's answer to a question, or nothing.
std::vector<Value> listed(const Giving& one, const char* ask, const char* field) {
    const Answer got = one.asked(ask);
    const Value* list = got.ok ? talcite::json::member(*got.ok, field) : nullptr;

    if (list == nullptr || list->array() == nullptr) return {};

    return *list->array();
}

// The daemon's mailbox when it has exactly one.
std::optional<Box> only_box(const Giving& one) {
    const std::vector<Value> all = listed(one, "boxes", "boxes");

    return all.size() == 1 ? box_of(all.front()) : std::nullopt;
}

// The id of the daemon's friend when it has exactly one, otherwise an empty string.
std::string friend_id_of(const Giving& one) {
    const std::vector<Value> all = listed(one, "friends", "friends");

    return all.size() == 1 ? text_of(talcite::json::member(all.front(), "id")) : std::string{};
}

// Two daemons that are already friends, made so through a friendship invitation, as in the program.
struct Pair {
    Giving giver;
    Giving taker;
    std::string kin;

    // Starts both daemons and waits until the taker sees the friendship as agreed.
    explicit Pair(const std::string& name)
        : giver(both(nooked(name + "-daje"))), taker(both(nooked(name + "-bierze"))) {
        Proposal friendly;

        friendly.name = "Znajomość";
        friendly.friendship = true;

        const auto [invitation, key] = giver.invited(friendly);

        static_cast<void>(taker.asked("befriend", Object{{"key", Value{spelled(key)}},
                                                        {"reaches", Value{giver.address().spelled()}},
                                                        {"name", Value{"Daje"}}}));

        OUGHT(eventually([this] {
            const std::vector<Value> all = listed(taker, "friends", "friends");

            return all.size() == 1 && text_of(talcite::json::member(all.front(), "bond")) == "agreed";
        }));

        kin = friend_id_of(giver);
    }
};

// The shared secret as the daemon with this state directory knows it, for talking as a friend
// directly.
std::optional<Kin> kin_in(const stdfs::path& state) {
    for (const Friend& one : recalled_friends(state, twa::codecs::json()).get())
        if (bond(one) == Bond::agreed) return Kin{one.id, one.secret};

    return std::nullopt;
}

// The refusal reason a question ended with: from the answer, from `Refused`, or the text of any
// other exception.
std::string refused_with(talcite::Promise<Value> one) {
    try {
        const Value got = std::move(one).timeout(patience).get();

        return text_of(talcite::json::member(got, "refused"));
    } catch (const Refused& why) {
        return why.reason();
    } catch (const std::exception& why) {
        return why.what();
    }
}

// A fresh directory with a film and its subtitles in a film directory, and a loose note.
stdfs::path filled_with(const std::string& name) {
    const stdfs::path root = nooked(name);

    written(root / "Heat (1995)" / "Heat.mkv", ladder(300'000));
    written(root / "Heat (1995)" / "Heat.srt", "1\n00:00:01,000 --> 00:00:02,000\nHeat\n");
    written(root / "notatka.txt", "nie do skrzynki");

    return root;
}

}

TRIAL("Mailboxes with friends: the direction seen from the other side, the record and the staging area at our end") {
    OUGHT(mirrored(twa::mail::Kind::sending) == twa::mail::Kind::receiving);
    OUGHT(mirrored(twa::mail::Kind::receiving) == twa::mail::Kind::sending);
    OUGHT(mirrored(twa::mail::Kind::both) == twa::mail::Kind::both);

    Box one;

    one.id = box_id();
    one.kin = friend_id();
    one.name = "Dla NAS-a";
    one.here = nooked("twa-skrzynki-zapis-koniec");
    one.kind = twa::mail::Kind::receiving;
    one.media = usual_media();
    one.course = Course::agreed;
    one.news = true;
    one.trouble = "unreachable";

    Box proposed = one;

    proposed.id = box_id();
    proposed.here.clear();
    proposed.course = Course::proposed;
    proposed.news = false;

    const stdfs::path folder = nooked("twa-skrzynki-zapis");

    kept_boxes(folder, twa::codecs::json(), {one, proposed}).get();

    SAME(recalled_boxes(folder, twa::codecs::json()).get(), (std::vector<Box>{one, proposed}));

    // An agreed mailbox without our end, and a malformed id, do not come back.
    Box broken = one;

    broken.here.clear();

    OUGHT(!box_of(described(broken)).has_value());

    broken = one;
    broken.kin = "krzywy";

    OUGHT(!box_of(described(broken)).has_value());

    broken = one;
    broken.id = "krzywy";

    OUGHT(!box_of(described(broken)).has_value());

    // A name that is too long is cut; the same id twice is the same mailbox; a record of another
    // version is not our record.
    Box named = one;

    named.name = std::string(300, 'a');

    const std::optional<Box> cut = box_of(described(named));

    OUGHT(cut && cut->name.size() == 200);

    kept_boxes(folder, twa::codecs::json(), {one, one}).get();

    SAME(recalled_boxes(folder, twa::codecs::json()).get().size(), std::size_t{1});

    written(folder / "boxes.json", text(encoded(twa::codecs::json(), Value{Object{{"version", Value{std::int64_t{2}}},
                                                                                   {"boxes", Value{Array{described(one)}}}}})));

    OUGHT(recalled_boxes(folder, twa::codecs::json()).get().empty());

    SAME(staging_of(one), one.here / ".twa" / "boxes" / one.id);

    const twa::mail::Mailbox box = mailbox_of(one);

    SAME(box.here, one.here);
    SAME(box.there, staging_of(one));
    OUGHT(box.moving);
    OUGHT(box.kind == twa::mail::Kind::receiving);
}

// A drop from the staging area moves the file, but the file stays at the friend's; the ledger
// remembers the friend's forest, so when the friend later deletes the file, it shows up here as a
// deletion and not as nothing.
TRIAL("Mailboxes with friends: a drop from the staging area records the friend's forest in the ledger") {
    Box one;

    one.id = box_id();
    one.kin = friend_id();
    one.name = "Od NAS-a";
    one.here = nooked("twa-skrzynki-ksiega-tu");
    one.kind = twa::mail::Kind::receiving;
    one.media = usual_media();
    one.course = Course::agreed;

    const stdfs::path at = stdfs::path{"Heat (1995)"} / "Heat.srt";
    const std::chrono::sys_seconds when{std::chrono::seconds{1'700'000'000}};

    written(staging_of(one) / at, "napisy");
    talcite::fs::modified(staging_of(one) / at, when).get();

    const twa::mail::Mailbox box = mailbox_of(one);
    const twa::mail::Post post{nooked("twa-skrzynki-ksiega-ustawienia"), {}, twa::codecs::json()};
    const twa::mail::Listing remote{{at, twa::mail::Found{twa::mail::Stamp{6, when}, false}}};

    twa::mail::Survey survey =
        twa::mail::compared(box, twa::mail::recalled(post, box).get(), twa::mail::listed(box.here, box.media).get(), remote);

    SAME(survey.differences.size(), std::size_t{1});

    const twa::mail::Delivery got = twa::mail::delivered(post, survey, {twa::mail::Choice{at, twa::mail::Side::there}}, nullptr, remote).get();

    OUGHT(stdfs::exists(one.here / at));
    OUGHT(!stdfs::exists(staging_of(one) / at));
    OUGHT(std::any_of(got.ledger.records.begin(), got.ledger.records.end(),
                      [&at](const twa::mail::Record& each) { return each.at == at && each.here && each.there; }));
}

TRIAL("Mailboxes with friends: a fetch of chosen files remembers the choice and comes back from its record") {
    const stdfs::path here = nooked("twa-skrzynki-pobranie-koniec");

    Fetch one = pulled(friend_id(), box_id(), {"203.0.113.7:50000"}, here, {stdfs::path{"Heat (1995)"} / "Heat.srt"},
                       std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));

    SAME(fetching_in(one), here / ".twa" / "boxes" / one.box);

    const std::vector<Shared> forest{Shared{0, stdfs::path{"Heat (1995)"} / "Heat.mkv", 300'000, {}, twa::shelf::Media::video},
                                     Shared{1, stdfs::path{"Heat (1995)"} / "Heat.srt", 40, {}, twa::shelf::Media::subtitle}};

    relisted(one, forest);

    SAME(one.files.size(), std::size_t{1});
    SAME(wanted_bytes(one), std::uint64_t{40});

    const stdfs::path folder = nooked("twa-skrzynki-pobranie");

    kept_fetches(folder, twa::codecs::json(), Fetches{"0123456789abcdef", {one}}).get();

    const Fetches back = recalled_fetches(folder, twa::codecs::json()).get();

    SAME(back.all.size(), std::size_t{1});

    if (back.all.size() == 1) {
        SAME(back.all.front(), one);
        SAME(back.all.front().refusal, std::string{});
    }
}

TRIAL("Mailboxes with friends: the same on both sides leaves nothing to move") {
    twa::mail::Mailbox box;

    box.name = "s";
    box.here = "/tu";
    box.there = "/tam";
    box.kind = twa::mail::Kind::both;

    const twa::mail::Stamp stamp{100, std::chrono::sys_seconds{std::chrono::seconds{1'000'000}}};

    twa::mail::Ledger ledger{"/tu", "/tam", {twa::mail::Record{"film.mkv", stamp, std::nullopt}}};

    const twa::mail::Survey same_both = twa::mail::compared(box, ledger, {{"film.mkv", twa::mail::Found{stamp, false}}},
                                                            {{"film.mkv", twa::mail::Found{stamp, false}}});

    OUGHT(same_both.differences.empty());
}

TRIAL("Mailboxes with friends: proposal, agreement, the mailbox's forest, fetching and closing") {
    const Pair pair{"twa-skrzynki-droga"};
    const stdfs::path given = filled_with("twa-skrzynki-droga-tu");
    const stdfs::path taken = nooked("twa-skrzynki-droga-tam");

    std::error_code why;

    stdfs::create_directories(taken, why);

#ifndef _WIN32
    // A file with the execute bit is runnable in the mailbox's forest; the friend's agreement
    // dialog will show that.
    stdfs::permissions(given / "Heat (1995)" / "Heat.mkv", stdfs::perms::owner_exec, stdfs::perm_options::add);
#endif

    // Without a friend it goes to nobody; without media kinds it is a malformed request.
    SAME(pair.giver.asked("offer-box", Object{{"friend", Value{friend_id()}}, {"name", Value{"x"}}, {"here", Value{talcite::fs::stored(given)}},
                                              {"kind", Value{"sending"}}, {"media", Value{"video"}}})
             .error,
         std::string{"unknown-friend"});
    SAME(pair.giver.asked("offer-box", Object{{"friend", Value{pair.kin}}, {"name", Value{"x"}}, {"here", Value{talcite::fs::stored(given)}},
                                              {"kind", Value{"sending"}}, {"media", Value{""}}})
             .error,
         std::string{"bad"});
    SAME(pair.giver.asked("offer-box", Object{{"friend", Value{pair.kin}}, {"name", Value{""}}, {"here", Value{talcite::fs::stored(given)}},
                                              {"kind", Value{"sending"}}, {"media", Value{"video"}}})
             .error,
         std::string{"bad"});
    SAME(pair.giver.asked("offer-box", Object{{"friend", Value{pair.kin}}, {"name", Value{"x"}}, {"here", Value{"wzgledny"}},
                                              {"kind", Value{"sending"}}, {"media", Value{"video"}}})
             .error,
         std::string{"bad"});

    // A proposal that did not arrive is not a mailbox: here, a friend no longer at any address.
    {
        std::string gone;

        {
            const Giving other = both(nooked("twa-skrzynki-droga-inny"));

            Proposal friendly;

            friendly.name = "Druga znajomość";
            friendly.friendship = true;

            const auto [invitation, key] = pair.giver.invited(friendly);

            static_cast<void>(other.asked("befriend", Object{{"key", Value{spelled(key)}},
                                                            {"reaches", Value{pair.giver.address().spelled()}},
                                                            {"name", Value{"Daje"}}}));

            OUGHT(eventually([&pair, &gone] {
                for (const Value& each : listed(pair.giver, "friends", "friends"))
                    if (const std::string id = text_of(talcite::json::member(each, "id")); id != pair.kin) gone = id;

                return !gone.empty();
            }));
        }

        OUGHT(!pair.giver.asked("offer-box", Object{{"friend", Value{gone}}, {"name", Value{"Nikomu"}}, {"here", Value{talcite::fs::stored(given)}},
                                                    {"kind", Value{"sending"}}, {"media", Value{"video"}}})
                   .error.empty());
        OUGHT(listed(pair.giver, "boxes", "boxes").empty());
        OUGHT(pair.giver.asked("unfriend", Object{{"friend", Value{gone}}}).ok.has_value());
    }

    const Answer offered = pair.giver.asked("offer-box", Object{{"friend", Value{pair.kin}},
                                                                {"name", Value{"Dla NAS-a"}},
                                                                {"here", Value{talcite::fs::stored(given)}},
                                                                {"kind", Value{"sending"}},
                                                                {"media", Value{media_of(usual_media())}}});

    OUGHT(offered.ok.has_value());

    const std::optional<Box> mine = only_box(pair.giver);
    const std::optional<Box> theirs = only_box(pair.taker);

    OUGHT(mine && theirs);

    if (!mine || !theirs) return;

    OUGHT(mine->course == Course::offered);
    OUGHT(theirs->course == Course::proposed);
    OUGHT(theirs->kind == twa::mail::Kind::receiving);
    SAME(theirs->id, mine->id);
    SAME(theirs->name, std::string{"Dla NAS-a"});
    OUGHT(theirs->here.empty());

    // Before the agreement there is neither a news notice nor a forest, also for a friend who asks
    // directly.
    SAME(pair.giver.asked("news-box", Object{{"box", Value{mine->id}}}).error, std::string{"bad"});
    SAME(pair.taker.asked("survey-box", Object{{"box", Value{theirs->id}}}).error, std::string{"bad"});

    if (const std::optional<Kin> taker_kin = kin_in(stdfs::temp_directory_path() / "twa-skrzynki-droga-bierze" / "stan")) {
        Visit talk = Visit::called(pair.giver.address(), *taker_kin, "komputer-biorcy", ciphers(), twa::codecs::json()).timeout(patience).get();

        SAME(refusal(talk.opened(mine->id)), std::string{"unknown"});

        talk.close();
    } else {
        OUGHT(false);
    }

    // The agreement: the other side's end, both sides ready.
    SAME(pair.taker.asked("accept-box", Object{{"box", Value{theirs->id}}, {"here", Value{"wzgledny"}}}).error, std::string{"bad"});
    OUGHT(pair.taker.asked("accept-box", Object{{"box", Value{theirs->id}}, {"here", Value{talcite::fs::stored(taken)}}}).ok.has_value());
    OUGHT(eventually([&pair] { return only_box(pair.giver) && only_box(pair.giver)->course == Course::agreed; }));
    OUGHT(only_box(pair.taker)->course == Course::agreed);

    // A second agreement has nothing to agree to.
    SAME(pair.taker.asked("accept-box", Object{{"box", Value{theirs->id}}, {"here", Value{talcite::fs::stored(taken)}}}).error, std::string{"bad"});

    // The sending side does not take: the forest goes only in the direction the mailbox flows.
    SAME(pair.giver.asked("survey-box", Object{{"box", Value{mine->id}}}).error, std::string{"unknown"});
    OUGHT(only_box(pair.giver) && only_box(pair.giver)->trouble == "unknown");

    // The "something new" notice reaches the other side; a survey clears it.
    OUGHT(pair.giver.asked("news-box", Object{{"box", Value{mine->id}}}).ok.has_value());
    OUGHT(eventually([&pair] { return only_box(pair.taker) && only_box(pair.taker)->news; }));

    const Answer surveyed = pair.taker.asked("survey-box", Object{{"box", Value{theirs->id}}});
    const Value* forest = surveyed.ok ? talcite::json::member(*surveyed.ok, "forest") : nullptr;

    OUGHT(forest != nullptr);

    if (forest == nullptr) return;

    const std::vector<Shared> seen = checked(*forest);

    SAME(seen.size(), std::size_t{2});

    for (const Shared& each : seen) OUGHT(talcite::fs::to_string(*each.shown.begin()) == "Heat (1995)");

#ifndef _WIN32
    OUGHT(std::any_of(seen.begin(), seen.end(), [](const Shared& each) { return each.shown.filename() == "Heat.mkv" && each.runnable; }));
    OUGHT(std::none_of(seen.begin(), seen.end(), [](const Shared& each) { return each.shown.filename() == "Heat.srt" && each.runnable; }));
#endif

    OUGHT(eventually([&pair] { return only_box(pair.taker) && !only_box(pair.taker)->news; }));

    // Fetching only the subtitles, into the staging area at our end, with the modification time
    // as at the source.
    SAME(pair.taker.asked("pull-box", Object{{"box", Value{theirs->id}}, {"files", Value{Array{}}}}).error, std::string{"bad"});

    const Answer pulled_one = pair.taker.asked(
        "pull-box", Object{{"box", Value{theirs->id}}, {"files", Value{Array{Value{talcite::fs::stored(stdfs::path{"Heat (1995)"} / "Heat.srt")}}}}});
    const Value* fetch = pulled_one.ok ? talcite::json::member(*pulled_one.ok, "fetch") : nullptr;
    const std::string id = fetch != nullptr ? text_of(talcite::json::member(*fetch, "id")) : std::string{};

    OUGHT(!id.empty());
    OUGHT(eventually([&pair, &id] {
        for (const Value& each : listed(pair.taker, "fetches", "fetches"))
            if (text_of(talcite::json::member(each, "id")) == id) return text_of(talcite::json::member(each, "stage")) == "done";

        return false;
    }));

    const stdfs::path arrived = staging_of(*only_box(pair.taker)) / "Heat (1995)" / "Heat.srt";

    OUGHT(stdfs::exists(arrived));
    OUGHT(!stdfs::exists(staging_of(*only_box(pair.taker)) / "Heat (1995)" / "Heat.mkv"));
    SAME(talcite::fs::modified(arrived).get(), talcite::fs::modified(given / "Heat (1995)" / "Heat.srt").get());

    // A second fetch into the same mailbox shares its staging area: forgetting the first takes away
    // only what the first brought.
    const Answer pulled_two = pair.taker.asked(
        "pull-box", Object{{"box", Value{theirs->id}}, {"files", Value{Array{Value{talcite::fs::stored(stdfs::path{"Heat (1995)"} / "Heat.mkv")}}}}});
    const Value* second = pulled_two.ok ? talcite::json::member(*pulled_two.ok, "fetch") : nullptr;
    const std::string other = second != nullptr ? text_of(talcite::json::member(*second, "id")) : std::string{};

    OUGHT(!other.empty());
    OUGHT(eventually([&pair, &other] {
        for (const Value& each : listed(pair.taker, "fetches", "fetches"))
            if (text_of(talcite::json::member(each, "id")) == other) return text_of(talcite::json::member(each, "stage")) == "done";

        return false;
    }));

    const stdfs::path video = staging_of(*only_box(pair.taker)) / "Heat (1995)" / "Heat.mkv";

    OUGHT(stdfs::exists(video));
    OUGHT(pair.taker.asked("forget-fetch", Object{{"fetch", Value{id}}}).ok.has_value());
    // Asked as twa asks: on Windows a file being deleted while a handle to it is still open is
    // refused to `stdfs::exists`, which throws, while for talcite it is already gone.
    OUGHT(eventually([&arrived] { return !talcite::fs::exists(arrived).get(); }));
    OUGHT(stdfs::exists(video));

    // Closing at the taker's: the mailbox disappears at the sharer's too.
    OUGHT(pair.taker.asked("close-box", Object{{"box", Value{theirs->id}}}).ok.has_value());
    OUGHT(!only_box(pair.taker));
    OUGHT(eventually([&pair] { return listed(pair.giver, "boxes", "boxes").empty(); }));
}

TRIAL("Mailboxes with friends: a stranger friend gets no forest, and an ended friendship takes the mailboxes away") {
    const Pair pair{"twa-skrzynki-obcy"};
    const stdfs::path given = filled_with("twa-skrzynki-obcy-tu");
    const stdfs::path taken = nooked("twa-skrzynki-obcy-tam");

    std::error_code why;

    stdfs::create_directories(taken, why);

    OUGHT(pair.giver.asked("offer-box", Object{{"friend", Value{pair.kin}},
                                               {"name", Value{"Skrzynka"}},
                                               {"here", Value{talcite::fs::stored(given)}},
                                               {"kind", Value{"both"}},
                                               {"media", Value{media_of(usual_media())}}})
              .ok.has_value());

    const std::optional<Box> theirs = only_box(pair.taker);

    OUGHT(theirs && theirs->kind == twa::mail::Kind::both);

    if (!theirs) return;

    OUGHT(pair.taker.asked("accept-box", Object{{"box", Value{theirs->id}}, {"here", Value{talcite::fs::stored(taken)}}}).ok.has_value());

    // A friend with a malformed mailbox id, or with an id that already exists, is refused.
    const std::optional<Kin> taker_kin = kin_in(stdfs::temp_directory_path() / "twa-skrzynki-obcy-bierze" / "stan");

    OUGHT(taker_kin.has_value());

    if (taker_kin) {
        Visit talk = Visit::called(pair.giver.address(), *taker_kin, "komputer-biorcy", ciphers(), twa::codecs::json()).timeout(patience).get();

        const auto proposal = [](const std::string& id) {
            return Object{{"ask", Value{"box"}}, {"id", Value{id}}, {"name", Value{"x"}}, {"kind", Value{"sending"}}, {"media", Value{"video"}}};
        };

        OUGHT(refused_with(talk.asked(proposal("krzywy"))).find("bad") != std::string::npos);
        OUGHT(refused_with(talk.asked(proposal(theirs->id))).find("bad") != std::string::npos);

        // Agreeing to a mailbox that is already agreed agrees to nothing.
        SAME(refused_with(talk.asked(Object{{"ask", Value{"box-agreed"}}, {"id", Value{theirs->id}}})), std::string{"unknown"});

        talk.close();
    }

    // Another friend cannot close someone else's mailbox.
    {
        const Giving other = both(nooked("twa-skrzynki-obcy-inny"));

        Proposal friendly;

        friendly.name = "Druga znajomość";
        friendly.friendship = true;

        const auto [invitation, key] = pair.giver.invited(friendly);

        static_cast<void>(other.asked("befriend", Object{{"key", Value{spelled(key)}},
                                                        {"reaches", Value{pair.giver.address().spelled()}},
                                                        {"name", Value{"Daje"}}}));

        std::optional<Kin> stranger;

        OUGHT(eventually([&stranger] {
            stranger = kin_in(stdfs::temp_directory_path() / "twa-skrzynki-obcy-inny" / "stan");

            return stranger.has_value();
        }));

        if (stranger) {
            Visit talk = Visit::called(pair.giver.address(), *stranger, "komputer-innego", ciphers(), twa::codecs::json()).timeout(patience).get();

            SAME(refused_with(talk.asked(Object{{"ask", Value{"box-closed"}}, {"id", Value{theirs->id}}})), std::string{"unknown"});
            SAME(refusal(talk.opened(theirs->id)), std::string{"unknown"});

            talk.close();
        }

        SAME(listed(pair.giver, "boxes", "boxes").size(), std::size_t{1});
    }

    // Someone with another key has no business here: neither a friendship nor a forest.
    SAME(refusal(Visit::called(pair.giver.address(), Kin{friend_id(), talcite::random(32)}, "obcy-komputer", ciphers(), twa::codecs::json())),
         std::string{"unknown"});

    // A friendship ended on the sharing side: the mailboxes disappear on both sides.
    OUGHT(pair.giver.asked("unfriend", Object{{"friend", Value{pair.kin}}}).ok.has_value());
    OUGHT(listed(pair.giver, "boxes", "boxes").empty());
    OUGHT(eventually([&pair] { return listed(pair.taker, "boxes", "boxes").empty(); }));
}

TRIAL("Mailboxes with friends: a survey that failed leaves a trouble, and the next one clears it") {
    const stdfs::path giving = nooked("twa-skrzynki-przerwa-daje");
    const stdfs::path given = filled_with("twa-skrzynki-przerwa-tu");
    const stdfs::path taken = nooked("twa-skrzynki-przerwa-tam");
    const auto started = [&giving] { return std::make_unique<Giving>(giving, Arranged{0, std::nullopt, nullptr, 300ms, true}); };

    std::unique_ptr<Giving> giver = started();
    const Giving taker = both(nooked("twa-skrzynki-przerwa-bierze"));

    {
        Proposal friendly;

        friendly.name = "Znajomość";
        friendly.friendship = true;

        const auto [invitation, key] = giver->invited(friendly);

        static_cast<void>(taker.asked("befriend", Object{{"key", Value{spelled(key)}},
                                                        {"reaches", Value{giver->address().spelled()}},
                                                        {"name", Value{"Daje"}}}));
    }

    OUGHT(eventually([&giver] { return !friend_id_of(*giver).empty(); }));

    OUGHT(giver->asked("offer-box", Object{{"friend", Value{friend_id_of(*giver)}},
                                           {"name", Value{"Skrzynka"}},
                                           {"here", Value{talcite::fs::stored(given)}},
                                           {"kind", Value{"sending"}},
                                           {"media", Value{media_of(usual_media())}}})
              .ok.has_value());

    const std::optional<Box> theirs = only_box(taker);

    OUGHT(theirs.has_value());

    if (!theirs) return;

    std::error_code why;

    stdfs::create_directories(taken, why);

    OUGHT(taker.asked("accept-box", Object{{"box", Value{theirs->id}}, {"here", Value{talcite::fs::stored(taken)}}}).ok.has_value());

    // The sharer goes down: the survey does not get through, and the mailbox remembers the trouble.
    giver.reset();

    OUGHT(!taker.asked("survey-box", Object{{"box", Value{theirs->id}}}).error.empty());
    OUGHT(only_box(taker) && !only_box(taker)->trouble.empty());

    // It comes back on its port: the next survey gets through and the trouble goes away.
    giver = started();

    OUGHT(eventually([&taker, &theirs] { return taker.asked("survey-box", Object{{"box", Value{theirs->id}}}).ok.has_value(); }));
    OUGHT(only_box(taker) && only_box(taker)->trouble.empty());
}

TRIAL("Mailboxes with friends: a friend proposes at most sixteen mailboxes, past that we refuse") {
    const Pair pair{"twa-skrzynki-tlok"};
    const stdfs::path given = filled_with("twa-skrzynki-tlok-tu");

    const auto offer = [&pair, &given](int which) {
        return pair.giver.asked("offer-box", Object{{"friend", Value{pair.kin}},
                                                    {"name", Value{"Skrzynka " + std::to_string(which)}},
                                                    {"here", Value{talcite::fs::stored(given)}},
                                                    {"kind", Value{"sending"}},
                                                    {"media", Value{media_of(usual_media())}}});
    };

    for (int which = 0; which < 16; ++which) OUGHT(offer(which).ok.has_value());

    SAME(offer(16).error, std::string{"crowded"});
    SAME(listed(pair.taker, "boxes", "boxes").size(), std::size_t{16});
    SAME(listed(pair.giver, "boxes", "boxes").size(), std::size_t{16});
}

// A friend's proposal with a name past the limit is cut at the limit, but never inside a letter:
// broken UTF-8 would stop every later save of the mailboxes and every answer that lists them.
TRIAL("Mailboxes with friends: a long proposed name is cut between letters") {
    const Pair pair{"twa-skrzynki-dluga"};

    // The giver learns of the agreement a moment after the taker does.
    std::optional<Kin> kin;

    OUGHT(eventually([&kin] { return (kin = kin_in(stdfs::temp_directory_path() / "twa-skrzynki-dluga-daje" / "stan")).has_value(); }));

    if (!kin) return;

    Visit talk = Visit::called(pair.taker.address(), *kin, "komputer-dawcy", ciphers(), twa::codecs::json()).timeout(patience).get();

    // 199 bytes of "a", then "ą" in two bytes: the limit of 200 falls inside it.
    const std::string name = std::string(199, 'a') + "\u0105";

    (void)talk.asked(Object{{"ask", Value{"box"}},
                            {"id", Value{std::string(32, 'b')}},
                            {"name", Value{name}},
                            {"kind", Value{"sending"}},
                            {"media", Value{"video"}}})
        .timeout(patience)
        .get();

    talk.close();

    const std::optional<Box> theirs = only_box(pair.taker);

    OUGHT(theirs.has_value());

    if (theirs) SAME(theirs->name, std::string(199, 'a'));
}

