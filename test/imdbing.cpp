#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/archive.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/progress.hpp"
#include "tal/testing.hpp"

#include "desk.hpp"
#include "imdb.hpp"

// IMDb's files made into twa's index and asked: the films and the series kept with their titles,
// the episodes and the ratings; titles sought whole and by words, with their form and year.

using namespace std::chrono_literals;
using tal::Path;
using twa::Form;
using twa::ImdbIndex;
using twa::ImdbTitle;
using twa::trial::Desk;

namespace {

// IMDb's four files, small, as they are laid out: the names of the fields first, tabs between
// the fields, "\N" for nothing.
const std::string ratings = "tconst\taverageRating\tnumVotes\n"
                            "tt0133093\t8.7\t2100000\n"
                            "tt0234215\t7.2\t600000\n"
                            "tt0903747\t9.5\t2200000\n";

const std::string numbers = "tconst\tparentTconst\tseasonNumber\tepisodeNumber\n"
                            "tt0959621\ttt0903747\t1\t1\n"
                            "tt1054724\ttt0903747\t1\t2\n"
                            "tt1054725\ttt0903747\t\\N\t\\N\n"
                            "tt5555555\ttt0000001\t1\t1\n";

const std::string basics = "tconst\ttitleType\tprimaryTitle\toriginalTitle\tisAdult\tstartYear\tendYear\truntimeMinutes\tgenres\n"
                           "tt0000001\tshort\tCarmencita\tCarmencita\t0\t1894\t\\N\t1\tDocumentary\n"
                           "tt0133093\tmovie\tThe Matrix\tThe Matrix\t0\t1999\t\\N\t136\tAction,Sci-Fi\n"
                           "tt0234215\tmovie\tThe Matrix Reloaded\tThe Matrix Reloaded\t0\t2003\t\\N\t138\tAction,Sci-Fi\n"
                           "tt0903747\ttvSeries\tBreaking Bad\tBreaking Bad\t0\t2008\t2013\t45\tCrime,Drama\n"
                           "tt0959621\ttvEpisode\tPilot\tPilot\t0\t2008\t\\N\t58\tCrime,Drama\n"
                           "tt1054724\ttvEpisode\tEpisode #1.2\tEpisode #1.2\t0\t2008\t\\N\t\\N\tCrime,Drama\n"
                           "tt1160419\tmovie\tDune: Part One\tDune\t0\t2021\t\\N\t155\tAction,Adventure\n"
                           "tt9999999\tmovie\tAdult\tAdult\t1\t2020\t\\N\t90\tAdult\n";

const std::string titles = "titleId\tordering\ttitle\tregion\tlanguage\ttypes\tattributes\tisOriginalTitle\n"
                           "tt0133093\t1\tMatrix\tPL\t\\N\t\\N\t\\N\t0\n"
                           "tt0133093\t2\tMatrix (Deutschland)\tDE\t\\N\t\\N\t\\N\t0\n"
                           "tt0903747\t1\tBreaking Bad\tXWW\t\\N\t\\N\t\\N\t0\n"
                           "tt1160419\t1\tDiuna\tPL\t\\N\t\\N\t\\N\t0\n"
                           "tt1160419\t2\tDiuna\tPL\t\\N\timdbDisplay\t\\N\t0\n"
                           "tt1160419\t3\tDune\t\\N\t\\N\toriginal\t\\N\t1\n"
                           "tt7777777\t1\tNobody\tPL\t\\N\t\\N\t\\N\t0\n";

// The four files packed into `folder` of `desk`, in the order twa reads them; their packed size.
std::uint64_t laid(Desk& desk, const Path& folder) {
    std::uint64_t made = 0;

    tal::wait(desk.loop, desk.memory->make(folder));

    for (std::size_t at = 0; at < twa::imdb_files.size(); ++at) {
        const std::string& text = at == 0 ? ratings : at == 1 ? numbers : at == 2 ? basics : titles;
        const tal::Bytes packed = tal::archive::gzipped(tal::bytes(text));

        made += packed.size();
        tal::wait(desk.loop, desk.memory->write(folder / std::string{twa::imdb_files[at]}, packed));
    }

    return made;
}

// The ids of `found`, in their order.
std::vector<std::string> ids(const std::vector<ImdbTitle>& found) {
    std::vector<std::string> made;

    for (const ImdbTitle& one : found) made.push_back(one.id);

    return made;
}

}

// The index made of the four files: films and series kept, a short, an adult title and episodes
// aside; their counted bytes those of the packed files. W12b: the genres of each title kept, and
// how many titles of 10 000 votes and more have each.
TRIAL("IMDb: the index made of its files keeps the films and the series, their ratings and episodes") {
    Desk desk;
    const Path folder{"/cfg/imdb"};
    const std::uint64_t packed = laid(desk, folder);
    const tal::Port<tal::fs::Files> files{desk.memory};
    tal::Progress progress;

    tal::wait(desk.loop, twa::build_imdb(files, folder, "2026-12-09", &progress, nullptr));

    SAME(progress.done(), packed);

    const std::shared_ptr<ImdbIndex> index = tal::wait(desk.loop, ImdbIndex::opened(files, folder / std::string{twa::imdb_index_name}));

    SAME(index->size(), std::size_t{4});
    SAME(index->date(), std::string{"2026-12-09"});

    const std::optional<ImdbTitle> matrix = tal::wait(desk.loop, index->found("tt0133093"));

    OUGHT(matrix.has_value());

    if (!matrix) return;

    SAME(matrix->title, std::string{"The Matrix"});
    SAME(matrix->form, Form::film);
    OUGHT(matrix->start == 1999 && !matrix->end);
    OUGHT(matrix->runtime == std::chrono::minutes{136});
    OUGHT(matrix->rating == 8.7);
    SAME(matrix->votes, std::uint32_t{2100000});
    OUGHT(matrix->others == (std::vector<std::string>{"Matrix"}));

    const auto mask = [](std::initializer_list<std::string_view> names) {
        std::uint32_t made = 0;

        for (const std::string_view name : names) made |= std::uint32_t{1} << static_cast<std::uint32_t>(std::find(twa::imdb_genres.begin(), twa::imdb_genres.end(), name) - twa::imdb_genres.begin());

        return made;
    };

    SAME(matrix->genres, mask({"Action", "Sci-Fi"}));

    std::vector<std::uint32_t> counted(twa::imdb_genres.size() + 1, 0);

    counted[0] = 3;

    for (const std::string_view name : {"Action", "Action", "Sci-Fi", "Sci-Fi", "Crime", "Drama"})
        ++counted[1 + static_cast<std::size_t>(std::find(twa::imdb_genres.begin(), twa::imdb_genres.end(), name) - twa::imdb_genres.begin())];

    SAME(index->genres(), counted);

    const std::optional<ImdbTitle> dune = tal::wait(desk.loop, index->found("tt1160419"));

    OUGHT(dune.has_value() && dune->original == "Dune" && dune->others == (std::vector<std::string>{"Diuna"}) && !dune->rating);
    OUGHT(!tal::wait(desk.loop, index->found("tt0000001")).has_value());
    OUGHT(!tal::wait(desk.loop, index->found("tt9999999")).has_value());
    OUGHT(!tal::wait(desk.loop, index->found("not an id")).has_value());

    const std::optional<ImdbTitle> series = tal::wait(desk.loop, index->found("tt0903747"));

    OUGHT(series.has_value() && series->form == Form::series && series->start == 2008 && series->end == 2013 && series->episodes == 2);

    const std::vector<twa::ImdbEpisode> episodes = tal::wait(desk.loop, index->episodes("tt0903747"));

    SAME(episodes.size(), std::size_t{2});

    if (episodes.size() == 2) {
        OUGHT(episodes[0].season == 1 && episodes[0].number == 1 && episodes[0].title == "Pilot" && episodes[0].runtime == std::chrono::minutes{58});
        OUGHT(episodes[1].season == 1 && episodes[1].number == 2 && episodes[1].title.empty() && !episodes[1].runtime);
    }

    OUGHT(tal::wait(desk.loop, index->episodes("tt0133093")).empty());
}

// A title is sought whole first, in any of its titles once normalized ("Diuna", "matrix"), then by
// its words, the rarest first; the form and the year keep what fits, the most voted first.
TRIAL("IMDb: titles sought whole, then by their words, with their form and year") {
    Desk desk;
    const Path folder{"/cfg/imdb"};
    const tal::Port<tal::fs::Files> files{desk.memory};

    (void)laid(desk, folder);
    tal::wait(desk.loop, twa::build_imdb(files, folder, "2026-12-09", nullptr, nullptr));

    const std::shared_ptr<ImdbIndex> index = tal::wait(desk.loop, ImdbIndex::opened(files, folder / std::string{twa::imdb_index_name}));
    const auto sought = [&](Form form, const std::string& title, std::optional<int> year) { return ids(tal::wait(desk.loop, index->sought(form, title, year, 20))); };

    OUGHT(sought(Form::film, "Diuna", 2021) == (std::vector<std::string>{"tt1160419"}));
    OUGHT(sought(Form::film, "DUNE", std::nullopt) == (std::vector<std::string>{"tt1160419"}));
    OUGHT(sought(Form::film, "The Matrix", 1999) == (std::vector<std::string>{"tt0133093"}));
    OUGHT(sought(Form::film, "Matrix", std::nullopt) == (std::vector<std::string>{"tt0133093"}));
    OUGHT(sought(Form::film, "Matrix", 2010).empty());
    OUGHT(sought(Form::film, "matrix reloaded", std::nullopt) == (std::vector<std::string>{"tt0234215"}));
    OUGHT(sought(Form::film, "reloaded", 2003) == (std::vector<std::string>{"tt0234215"}));
    OUGHT(sought(Form::film, "breaking bad", std::nullopt).empty());
    OUGHT(sought(Form::series, "Breaking Bad", 2010) == (std::vector<std::string>{"tt0903747"}));
    OUGHT(sought(Form::series, "Breaking Bad", 2020).empty());
    OUGHT(sought(Form::film, "nothing like this", std::nullopt).empty());
    OUGHT(sought(Form::film, "", std::nullopt).empty());
}

// The index takes the old one's place only once whole; a file that is not twa's index is
// malformed.
TRIAL("IMDb: an index written anew replaces the old once whole; another file is refused") {
    Desk desk;
    const Path folder{"/cfg/imdb"};
    const tal::Port<tal::fs::Files> files{desk.memory};

    (void)laid(desk, folder);
    tal::wait(desk.loop, desk.memory->write(folder / std::string{twa::imdb_index_name}, tal::bytes("old")));

    bool refused = false;

    try {
        (void)tal::wait(desk.loop, ImdbIndex::opened(files, folder / std::string{twa::imdb_index_name}));
    } catch (const tal::Trouble& why) {
        refused = why.kind() == tal::Kind::malformed;
    }

    OUGHT(refused);

    tal::wait(desk.loop, twa::build_imdb(files, folder, "2026-12-10", nullptr, nullptr));

    OUGHT(tal::wait(desk.loop, ImdbIndex::opened(files, folder / std::string{twa::imdb_index_name}))->date() == "2026-12-10");

    std::vector<std::string> names;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(folder))) names.emplace_back(one.where.name());

    OUGHT(std::find(names.begin(), names.end(), std::string{twa::imdb_index_name} + ".part") == names.end());
}

// W12f. The crew of IMDb's films made of title.crew and name.basics beside the index: of the films
// of the index with 500 votes or more alone (a film without votes and a series pass), who directed
// and who wrote each, one who did both once; what each made; the names of those people alone.
// Made without name.basics, it has no names.
TRIAL("IMDb: the crew of its films, who made what, and their names") {
    Desk desk;
    const Path folder{"/cfg/imdb"};
    const tal::Port<tal::fs::Files> files{desk.memory};
    const std::string crew = "tconst\tdirectors\twriters\n"
                             "tt0133093\tnm0905154,nm0905152\tnm0905152,nm0905154\n"
                             "tt0234215\tnm0905154,nm0905152\tnm0905154\n"
                             "tt0903747\t\\N\tnm0319213\n"
                             "tt1160419\tnm0898288\tnm0898288,nm0123785\n";
    const std::string names = "nconst\tprimaryName\tbirthYear\tdeathYear\tprimaryProfession\tknownForTitles\n"
                              "nm0000001\tFred Astaire\t1899\t1987\tactor\ttt0050419\n"
                              "nm0898288\tDenis Villeneuve\t1967\t\\N\tdirector\ttt1160419\n"
                              "nm0905152\tLilly Wachowski\t1967\t\\N\twriter\ttt0133093\n"
                              "nm0905154\tLana Wachowski\t1965\t\\N\twriter\ttt0133093\n";

    (void)laid(desk, folder);
    tal::wait(desk.loop, twa::build_imdb(files, folder, "2026-12-09", nullptr, nullptr));
    tal::wait(desk.loop, desk.memory->write(folder / std::string{twa::imdb_crew_file}, tal::archive::gzipped(tal::bytes(crew))));
    tal::wait(desk.loop, desk.memory->write(folder / std::string{twa::imdb_names_file}, tal::archive::gzipped(tal::bytes(names))));

    tal::Progress progress;

    tal::wait(desk.loop, twa::build_imdb_crew(files, folder, "2026-12-12", true, &progress, nullptr));

    const std::shared_ptr<twa::ImdbCrew> made = tal::wait(desk.loop, twa::ImdbCrew::opened(files, folder / std::string{twa::imdb_crew_name}));

    SAME(made->date(), std::string{"2026-12-12"});
    OUGHT(made->named());
    SAME(made->creators(133093), (std::vector<twa::Creator>{{905152, true, true}, {905154, true, true}}));
    SAME(made->creators(234215), (std::vector<twa::Creator>{{905152, true, false}, {905154, true, true}}));
    OUGHT(made->creators(1160419).empty());
    OUGHT(made->creators(903747).empty());
    SAME(made->works(905154), (std::vector<std::uint32_t>{133093, 234215}));
    OUGHT(made->works(898288).empty());
    SAME(made->name(905154), std::string{"Lana Wachowski"});
    SAME(made->name(905152), std::string{"Lilly Wachowski"});
    SAME(made->name(1), std::string{});
    SAME(twa::person_id(905154), std::string{"nm0905154"});
    SAME(twa::person_number("nm0905154"), std::optional<std::uint32_t>{905154});
    OUGHT(!twa::person_number("tt0133093").has_value());

    tal::wait(desk.loop, twa::build_imdb_crew(files, folder, "2026-12-12", false, nullptr, nullptr));

    const std::shared_ptr<twa::ImdbCrew> nameless = tal::wait(desk.loop, twa::ImdbCrew::opened(files, folder / std::string{twa::imdb_crew_name}));

    OUGHT(!nameless->named());
    SAME(nameless->name(905154), std::string{});
    SAME(nameless->works(905152), (std::vector<std::uint32_t>{133093, 234215}));
}
