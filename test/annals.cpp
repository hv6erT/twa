#include "annals.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <string>
#include <system_error>

#include "twa/codecs.hpp"

#include "journal.hpp"

// Histories of a given shape for the trials. Executions write their entries through the journal;
// a trial that needs an entry with particular steps, or a damaged one, lays the file down itself.

namespace stdfs = std::filesystem;

// An entry written straight to the history as a whole entry file. One without a number gets the
// one after the highest number present, as an execution would.
twa::shelf::Entry recorded(const stdfs::path& root, twa::shelf::Entry entry) {
    const stdfs::path folder = root / ".twa" / "history";

    std::error_code why;

    stdfs::create_directories(folder, why);

    if (entry.number == 0) {
        std::uint64_t most = 0;

        for (const auto& one : stdfs::directory_iterator{folder, why})
            if (const std::optional<std::uint64_t> number = twa::shelf::number_in(one.path())) most = std::max(most, *number);

        entry.number = most + 1;
    }

    const talcite::Bytes bytes = twa::shelf::coded(twa::codecs::json(), twa::shelf::written(entry));

    std::ofstream{folder / twa::shelf::file_of(entry.number), std::ios::binary}.write(reinterpret_cast<const char*>(bytes.data()),
                                                                                   static_cast<std::streamsize>(bytes.size()));

    return entry;
}

// The changes from outside twa, with a walk of the library taken now, as an execution takes it.
std::optional<twa::shelf::Entry> noticed(twa::shelf::History& history) {
    return history.noticed(twa::shelf::surveyed(history.root()).get()).get();
}
