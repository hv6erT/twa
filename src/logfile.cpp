#include "logfile.hpp"

#include <utility>

#include "tal/bytes.hpp"
#include "tal/trouble.hpp"

namespace twa {

// Keeps the log in `file` through `files` from now on; its first write after is whole.
void LogFile::keep(tal::Port<tal::fs::Files> files, tal::Path file) {
    files_ = std::move(files);
    file_ = std::move(file);
    fresh_ = true;
}

// Adds `line` (without its end of line) at the end of the file, after what waits to be written.
void LogFile::append(std::string_view line) {
    if (!kept()) return;

    appended_.append(line);
    appended_.push_back('\n');
    ++lines_;
    write();
}

// Writes `whole` as the whole file in place of what it holds, of what waits to be written too:
// whole or not at all. Lines appended later go after it.
void LogFile::rewrite(std::string whole) {
    if (!kept()) return;

    lines_ = static_cast<std::size_t>(std::count(whole.begin(), whole.end(), '\n'));
    whole_ = std::move(whole);
    appended_.clear();
    fresh_ = false;
    failed_ = false;
    write();
}

// Whether the next change should rewrite the file whole rather than append to it: the first write
// since it is kept, after a write that failed, or once it holds more than twice the lines that
// `living` (what is alive in it) needs, past a few.
bool LogFile::whole_wanted(std::size_t living) const { return fresh_ || failed_ || lines_ > 2 * living + 16; }

// Starts the writing of what waits, unless it is under way: it takes what came meanwhile too.
void LogFile::write() {
    if (writing_) return;

    writing_ = true;
    scope_.run(write_waiting());
}

// Writes what waits, whole first when it is to be, the lines appended after, for as long as more
// comes; a write that fails is told by `whole_wanted`, so that the next change writes it whole.
tal::Task<void> LogFile::write_waiting() {
    while (whole_ || !appended_.empty()) {
        if (whole_) {
            const std::string text = std::move(*whole_);

            whole_.reset();

            try {
                try {
                    tal::Task<void> making = (**files_).make(file_.parent());

                    co_await std::move(making);
                } catch (const tal::Trouble&) {
                }

                tal::Task<void> writing = (**files_).write(file_, tal::bytes(text));

                co_await std::move(writing);
            } catch (const tal::Trouble&) {
                failed_ = true;
            }

            continue;
        }

        const std::string lines = std::exchange(appended_, std::string{});

        try {
            tal::Task<tal::fs::File> opening = (**files_).open(file_, tal::fs::Mode::append);
            tal::fs::File file = co_await std::move(opening);
            tal::Task<std::uint64_t> sizing = file.size();
            const std::uint64_t end = co_await std::move(sizing);
            tal::Task<void> writing = file.write(end, tal::bytes(lines));

            co_await std::move(writing);
        } catch (const tal::Trouble&) {
            failed_ = true;
        }
    }

    writing_ = false;
}

// The lines of `text`, without their ends (LF or CR LF); none after a last end of line.
std::vector<std::string_view> lines_of(std::string_view text) {
    std::vector<std::string_view> made;

    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);

        if (line.ends_with('\r')) line.remove_suffix(1);

        made.push_back(line);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    }

    return made;
}

}
