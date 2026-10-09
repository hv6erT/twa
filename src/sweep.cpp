#include "sweep.hpp"

#include <algorithm>
#include <exception>
#include <memory>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/scan.hpp"
#include "twa/lang.hpp"

// **Skan tego, co przyszło przez sieć**, zanim trafi na miejsce (S2e). Program antywirusowy jest
// systemu (`talcite::scan`): na Windows usługa załączników, która woła Defendera albo inny
// zarejestrowany program i przy okazji zapisuje znak pochodzenia, na Linuksie ClamAV, gdy jest.
// Pliki po kolei — program antywirusowy i tak pracuje na jednym dysku. Plik uznany za groźny zostaje
// tam, gdzie był, a wołający nie bierze korzenia, pod którym leży.
namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

using Files = std::vector<stdfs::path>;

talcite::Promise<Files> gathered(std::shared_ptr<const Files> roots, std::size_t at, Files made) {
    if (at == roots->size())
        return talcite::Promise<Files>{[made = std::move(made)](auto resolve, auto) mutable { resolve(std::move(made)); }};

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

talcite::Promise<Swept> scanned(std::shared_ptr<const Files> files, std::size_t at, std::string source, Swept made) {
    if (at == files->size())
        return talcite::Promise<Swept>{[made = std::move(made)](auto resolve, auto) mutable { resolve(std::move(made)); }};

    const stdfs::path one = (*files)[at];

    return talcite::scan::scanned(one, source).then([files, at, source, made = std::move(made), one](const talcite::scan::Scanned& got) mutable {
        if (got.verdict == talcite::scan::Verdict::infected) made.infected.push_back(one);

        if (got.verdict == talcite::scan::Verdict::unknown) ++made.unanswered;

        return scanned(files, at + 1, std::move(source), std::move(made));
    });
}

}

Sweeping sweeping_of(const Settings& settings) {
    try {
        const std::string said = settings.get<std::string>("share", "scan");

        if (said == "off") return Sweeping::off;

        if (said == "ask") return Sweeping::asking;
    } catch (const std::exception&) {
    }

    return Sweeping::automatic;
}

talcite::Promise<Swept> swept(std::vector<stdfs::path> roots, std::string source) {
    return gathered(std::make_shared<const Files>(std::move(roots)), 0, {}).then([source = std::move(source)](Files files) {
        Swept made;

        made.files = files.size();

        return scanned(std::make_shared<const Files>(std::move(files)), 0, source, std::move(made));
    });
}

std::string flagged(const std::vector<stdfs::path>& infected) {
    std::string names;

    for (const stdfs::path& one : infected) names += (names.empty() ? "" : ", ") + talcite::fs::to_string(one.filename());

    return filled(Lang::instance().get("sweep", "infected"), {names});
}

bool holds(const stdfs::path& root, const std::vector<stdfs::path>& files) {
    const stdfs::path base = root.lexically_normal();

    return std::any_of(files.begin(), files.end(), [&base](const stdfs::path& one) {
        const stdfs::path inner = one.lexically_normal().lexically_relative(base);

        return !inner.empty() && *inner.begin() != "..";
    });
}

}
