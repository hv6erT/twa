#include "sweep.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <memory>
#include <string_view>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/scan.hpp"
#include "twa/lang.hpp"
#include "twa/places.hpp"

#include "worded.hpp"

#include "messages.hpp"

// Scanning what arrived over the network before it goes into place. The antivirus program is the
// system's own (`talcite::scan`): on Windows the attachment service, which calls Defender or another
// registered program and also records the mark of origin; on Linux ClamAV, when present. Files are
// scanned one after another, since the antivirus works on a single disk anyway. A file judged
// dangerous stays where it was, and the caller does not take the root it lies under.
namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

using Files = std::vector<stdfs::path>;

// Collects every file under the roots, starting at root number `at`: a root that is a file is
// taken as it is, a folder is walked recursively. The result is `made` with the files appended.
talcite::Promise<Files> gathered(std::shared_ptr<const Files> roots, std::size_t at, Files made) {
    if (at == roots->size())
        return talcite::ready(Files(std::move(made)));

    const stdfs::path root = (*roots)[at];

    return talcite::fs::entry(root).then([roots, at, made = std::move(made), root](const talcite::fs::Entry& one) mutable -> talcite::Promise<Files> {
        if (one.kind == talcite::fs::Kind::file) {
            made.push_back(root);

            return gathered(roots, at + 1, std::move(made));
        }

        return talcite::fs::walk(root).then([roots, at, made = std::move(made)](const std::vector<talcite::fs::Entry>& inside) mutable {
            for (const talcite::fs::Entry& each : inside)
                if (each.kind == talcite::fs::Kind::file) made.push_back(each.where);

            return gathered(roots, at + 1, std::move(made));
        });
    });
}

// Scans the files one by one from number `at`, adding to `made` each file judged infected and
// counting each one the antivirus could not judge.
talcite::Promise<Swept> scanned(std::shared_ptr<const Files> files, std::size_t at, std::string source, Swept made) {
    if (at == files->size())
        return talcite::ready(Swept(std::move(made)));

    const stdfs::path one = (*files)[at];

    return talcite::scan::scanned(one, source).then([files, at, source, made = std::move(made), one](const talcite::scan::Scanned& got) mutable {
        if (got.verdict == talcite::scan::Verdict::infected) made.infected.push_back(one);

        if (got.verdict == talcite::scan::Verdict::unknown) ++made.unanswered;

        return scanned(files, at + 1, std::move(source), std::move(made));
    });
}

}

// How incoming files are scanned with the system's antivirus, read from `share.scan`: "off" turns
// scanning off, "ask" asks first, and anything else (or a missing setting) scans automatically.
Sweeping sweeping_of(const Settings& settings) {
    static constexpr std::array<std::pair<Sweeping, std::string_view>, 3> words{
        {{Sweeping::automatic, "auto"}, {Sweeping::asking, "ask"}, {Sweeping::off, "off"}}};

    try {
        return tabled_value(words, settings.get<std::string>("share", "scan")).value_or(Sweeping::automatic);
    } catch (const std::exception&) {
        return Sweeping::automatic;
    }
}

// Scans every file under the roots. The result lists the files judged dangerous, the number of
// files scanned and how many got no answer (no antivirus program, or it could not tell).
talcite::Promise<Swept> swept(std::vector<stdfs::path> roots, std::string source) {
    return gathered(std::make_shared<const Files>(std::move(roots)), 0, {}).then([source = std::move(source)](Files files) {
        Swept made;

        made.files = files.size();

        return scanned(std::make_shared<const Files>(std::move(files)), 0, source, std::move(made));
    });
}

// A sentence for the user naming the files the antivirus judged dangerous.
std::string flagged(const std::vector<stdfs::path>& infected) {
    std::string names;

    for (const stdfs::path& one : infected) names += (names.empty() ? "" : ", ") + talcite::fs::to_string(one.filename());

    return filled(Lang::instance().get("sweep", "infected"), {names});
}

// The hint line after a scan: it says so when the scanner answered for no file, and is empty
// otherwise.
std::string unanswered(const Swept& got) {
    return got.files > 0 && got.unanswered == got.files ? Lang::instance().get("sweep", "unanswered") : std::string{};
}

// The question asked before scanning `many` files when the setting says to ask: Yes scans, No goes
// on without.
std::shared_ptr<Question> sweep_asked(std::size_t many) {
    const Lang& said = Lang::instance();

    return std::make_shared<Question>(said.get("sweep", "title"), filled(said.counted(many, "sweep", "asked"), {std::to_string(many)}), false,
                                      std::vector<const char*>{"yes", "no"});
}

// Whether any of the files is the root itself or lies under it.
bool holds(const stdfs::path& root, const std::vector<stdfs::path>& files) {
    return std::any_of(files.begin(), files.end(), [&root](const stdfs::path& one) { return within(one, root); });
}

}
