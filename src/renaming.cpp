#include "renaming.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <ctime>
#include <set>
#include <unordered_map>

#include "tal/text.hpp"

#include "filter.hpp"
#include "library.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The name an entry goes under for a moment while names change places begins with this.
constexpr std::string_view passing = ".twa-rename-";

// The form of a moment when a field gives none.
constexpr std::string_view year_first = "RRRR-MM-DD";

// Whether `one` is a folder or a link to one.
bool foldered(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// The name `name` as the system tells names apart: on Windows (`windows`) without case.
std::string told_apart(std::string_view name, bool windows) { return windows ? tal::text::folded(name) : std::string{name}; }

// The extension of `name` with its dot; empty for a folder (`folder`) and a name without one.
std::string ending_of(const std::string& name, bool folder) {
    const tal::Path whole{name};
    const std::string_view extension = folder ? std::string_view{} : whole.extension();

    return extension.empty() ? std::string{} : "." + std::string{extension};
}

// A part of a mask: text as it stands, or a field.
struct Part {
    enum class Kind { text, name, extension, counter, date, folder, fact };

    Kind kind = Kind::text;
    std::string text{};
    std::size_t from = 1;
    std::optional<std::size_t> upto{};
    Fact fact = Fact::title;
    std::size_t digits = 1;
    std::optional<std::string> instead{};
};

// A mask taken apart, or why it cannot be.
struct Mask {
    std::vector<Part> parts;
    std::string fault;
};

// The whole of `text` as a number, or none.
std::optional<long long> number_of(std::string_view text) {
    long long made = 0;
    const auto [end, fault] = std::from_chars(text.data(), text.data() + text.size(), made);

    return fault == std::errc{} && end == text.data() + text.size() && !text.empty() ? std::optional<long long>{made} : std::nullopt;
}

// Whether `text`, the characters of a field to take ("2-5", "3-", "4"), can be read; put in `one`.
bool ranged(std::string_view text, Part& one) {
    if (text.empty()) return true;

    const std::size_t dash = text.find('-');
    const std::optional<long long> from = number_of(text.substr(0, dash));

    if (!from || *from < 1) return false;

    one.from = static_cast<std::size_t>(*from);

    if (dash == std::string_view::npos) {
        one.upto = one.from;

        return true;
    }

    if (dash + 1 == text.size()) return true;

    const std::optional<long long> upto = number_of(text.substr(dash + 1));

    if (!upto || *upto < *from) return false;

    one.upto = static_cast<std::size_t>(*upto);

    return true;
}

// The field of what is known of an entry (`Fact`) between the brackets, `text`: its word, after ":"
// how it is written (the digits of a number, the form of a moment) and after "|" what stands in its
// place where it is not known; none when there is no such field.
std::optional<Part> fact_field(std::string_view text) {
    const std::size_t bar = text.find('|');
    const std::string_view field = text.substr(0, bar);
    const std::size_t colon = field.find(':');
    const std::optional<Fact> fact = fact_named(field.substr(0, colon));

    if (!fact) return std::nullopt;

    Part made;

    made.kind = Part::Kind::fact;
    made.fact = *fact;
    made.text = std::string{year_first};
    made.digits = *fact == Fact::track || *fact == Fact::season || *fact == Fact::episode ? 2 : 1;

    if (bar != std::string_view::npos) made.instead = std::string{text.substr(bar + 1)};

    if (colon == std::string_view::npos) return made;

    const std::string_view how = field.substr(colon + 1);

    if (*fact == Fact::taken) {
        made.text = std::string{how};

        return how.empty() ? std::nullopt : std::optional<Part>{made};
    }

    const std::optional<long long> digits = number_of(how);

    if (!digits || *digits < 1 || *digits > 9 || !(*fact == Fact::track || *fact == Fact::disc || *fact == Fact::season || *fact == Fact::episode)) return std::nullopt;

    made.digits = static_cast<std::size_t>(*digits);

    return made;
}

// The field between the brackets, `text`, or none when there is no such field.
std::optional<Part> field_of(std::string_view text) {
    if (text.empty()) return std::nullopt;

    if (const std::optional<Part> fact = fact_field(text)) return fact;

    const char letter = text.front();
    const std::string_view rest = text.substr(1);
    Part made;

    switch (letter) {
        case 'N':
        case 'n': made.kind = Part::Kind::name; return ranged(rest, made) ? std::optional<Part>{made} : std::nullopt;
        case 'P':
        case 'p': made.kind = Part::Kind::folder; return ranged(rest, made) ? std::optional<Part>{made} : std::nullopt;
        case 'E':
        case 'e': made.kind = Part::Kind::extension; return rest.empty() ? std::optional<Part>{made} : std::nullopt;
        case 'C':
        case 'c': made.kind = Part::Kind::counter; return rest.empty() ? std::optional<Part>{made} : std::nullopt;
        case 'D':
        case 'd':
            made.kind = Part::Kind::date;
            made.text = std::string{year_first};

            if (rest.empty()) return made;

            if (rest.front() != ':' || rest.size() == 1) return std::nullopt;

            made.text = std::string{rest.substr(1)};

            return made;
        default: return std::nullopt;
    }
}

// The mask `text` taken apart: fields in brackets, "[[" a bracket itself, anything else as it is.
Mask taken_apart(std::string_view text) {
    Mask made;
    std::string plain;
    const auto close = [&made, &plain] {
        if (!plain.empty()) made.parts.push_back(Part{Part::Kind::text, std::move(plain)});

        plain.clear();
    };

    for (std::size_t at = 0; at < text.size();) {
        if (text[at] != '[') {
            plain += text[at++];

            continue;
        }

        if (at + 1 < text.size() && text[at + 1] == '[') {
            plain += '[';
            at += 2;

            continue;
        }

        const std::size_t end = text.find(']', at);

        if (end == std::string_view::npos) {
            made.fault = said::renaming::unclosed();

            return made;
        }

        const std::optional<Part> field = field_of(text.substr(at + 1, end - at - 1));

        if (!field) {
            made.fault = said::renaming::unknown(std::string{text.substr(at, end - at + 1)});

            return made;
        }

        close();
        made.parts.push_back(*field);
        at = end + 1;
    }

    close();

    return made;
}

// The characters of `text` that `part` takes.
std::string cut_of(const std::string& text, const Part& part) {
    if (part.from == 1 && !part.upto) return text;

    const std::vector<std::string_view> clusters = tal::text::clusters(text);
    std::string made;

    for (std::size_t at = part.from - 1; at < clusters.size() && (!part.upto || at < *part.upto); ++at) made += clusters[at];

    return made;
}

// `value` in at least `width` digits.
std::string padded(long long value, std::size_t width) {
    std::string digits = std::to_string(value < 0 ? -value : value);

    if (digits.size() < width) digits.insert(0, width - digits.size(), '0');

    return value < 0 ? "-" + digits : digits;
}

// The moment `local` as `format` writes it: RRRR (or YYYY) and RR (or YY)
// the year, MM the month, DD the day, hh the hour, mm the minutes, ss the seconds, anything else as
// it is.
std::string dated(const std::tm& local, std::string_view format) {
    const int year = local.tm_year + 1900;
    std::string made;

    for (std::size_t at = 0; at < format.size();) {
        const std::string_view rest = format.substr(at);

        if (rest.starts_with("RRRR") || rest.starts_with("YYYY")) {
            made += padded(year, 4);
            at += 4;
        } else if (rest.starts_with("RR") || rest.starts_with("YY")) {
            made += padded(year % 100, 2);
            at += 2;
        } else if (rest.starts_with("MM")) {
            made += padded(local.tm_mon + 1, 2);
            at += 2;
        } else if (rest.starts_with("DD")) {
            made += padded(local.tm_mday, 2);
            at += 2;
        } else if (rest.starts_with("hh")) {
            made += padded(local.tm_hour, 2);
            at += 2;
        } else if (rest.starts_with("mm")) {
            made += padded(local.tm_min, 2);
            at += 2;
        } else if (rest.starts_with("ss")) {
            made += padded(local.tm_sec, 2);
            at += 2;
        } else {
            made += rest.front();
            ++at;
        }
    }

    return made;
}

// The moment `when` in the time of this place.
std::tm local_of(std::chrono::system_clock::time_point when) {
    const std::time_t moment = std::chrono::system_clock::to_time_t(when);
    std::tm made{};

#ifdef _WIN32
    (void)localtime_s(&made, &moment);
#else
    (void)localtime_r(&moment, &made);
#endif

    return made;
}

// The moment `text` says as photos do, in the time of the place they were taken in
// ("2024-07-08T09:10:11"); none for another text.
std::optional<std::tm> taken_of(std::string_view text) {
    if (text.size() < 19) return std::nullopt;

    const std::array<std::string_view, 6> parts{text.substr(0, 4), text.substr(5, 2), text.substr(8, 2), text.substr(11, 2), text.substr(14, 2), text.substr(17, 2)};
    std::array<int, 6> numbers{};

    for (std::size_t at = 0; at < parts.size(); ++at) {
        const std::optional<long long> number = number_of(parts[at]);

        if (!number) return std::nullopt;

        numbers[at] = static_cast<int>(*number);
    }

    std::tm made{};

    made.tm_year = numbers[0] - 1900;
    made.tm_mon = numbers[1] - 1;
    made.tm_mday = numbers[2];
    made.tm_hour = numbers[3];
    made.tm_min = numbers[4];
    made.tm_sec = numbers[5];

    return made;
}

// The number `text` begins with, and any that follow it ("05-06"), in at least `digits` digits.
std::string numbered(const std::string& text, std::size_t digits) {
    std::string made;

    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find_first_not_of("0123456789", at), text.size());

        if (end == at) {
            made += text[at++];

            continue;
        }

        const std::optional<long long> number = number_of(std::string_view{text}.substr(at, end - at));

        made += number ? padded(*number, digits) : text.substr(at, end - at);
        at = end;
    }

    return made;
}

// What the field `part` stands for by what is known of an entry (`facts`), fit for a name
// (`file_safe`); none when it is not known and nothing is to stand in its place.
std::optional<std::string> told(const Part& part, const Facts& facts) {
    const auto found = facts.values.find(part.fact);

    if (found == facts.values.end()) return part.instead;

    switch (part.fact) {
        case Fact::track:
        case Fact::disc:
        case Fact::season:
        case Fact::episode: return file_safe(numbered(found->second, part.digits));
        case Fact::taken: {
            const std::optional<std::tm> when = taken_of(found->second);

            return when ? std::optional<std::string>{dated(*when, part.text)} : part.instead;
        }
        default: break;
    }

    const std::string safe = file_safe(found->second);

    return safe.empty() ? part.instead : std::optional<std::string>{safe};
}

// The capital of each small letter, found once by going back from what tal makes small; a letter
// with more than one keeps the first.
const std::unordered_map<char32_t, char32_t>& capitals() {
    static const std::unordered_map<char32_t, char32_t> made = [] {
        constexpr char32_t past = 0x1E944;
        std::unordered_map<char32_t, char32_t> found;

        for (char32_t one = U'A'; one < past; ++one)
            if (const char32_t small = tal::text::lowered(one); small != one) found.try_emplace(small, one);

        return found;
    }();

    return made;
}

// `text` in the case `how` asks for. A word goes on through letters, digits and an apostrophe.
std::string recased(const std::string& text, Casing how) {
    if (how == Casing::kept) return text;

    const std::string small = tal::text::lowered(text);

    if (how == Casing::lower) return small;

    std::string made;
    bool inside = false;
    bool begun = false;

    for (std::size_t at = 0; at < small.size();) {
        const std::size_t from = at;
        const std::optional<char32_t> letter = tal::text::decoded(small, at);
        const std::string_view whole = std::string_view{small}.substr(from, at - from);

        if (!letter) {
            made += whole;

            continue;
        }

        const bool wordly = tal::text::in_word(*letter) && *letter != U'_';
        const bool raised = how == Casing::upper || (wordly && !inside && (how == Casing::words || !begun));
        const auto capital = capitals().find(*letter);

        if (raised && capital != capitals().end()) tal::text::append_utf8(made, capital->second);
        else made += whole;

        begun = begun || wordly;
        inside = wordly || (inside && (*letter == U'\'' || *letter == U'’'));
    }

    return made;
}

// What is found and replaced, as the filter finds it.
Filter finder(const RenameRules& rules) {
    Filtering how;

    how.matching = rules.pattern ? Matching::pattern : Matching::text;
    how.cased = rules.cased;

    return Filter{rules.find, how};
}

// The replacement `text` for one find in `name`: "$1" to "$99" a group, "$&" all that was found,
// "$$" a dollar.
std::string expanded(std::string_view text, const std::string& name, const std::vector<Filter::Reach>& found) {
    std::string made;
    const auto digit = [](char one) { return one >= '0' && one <= '9'; };

    for (std::size_t at = 0; at < text.size(); ++at) {
        if (text[at] != '$' || at + 1 == text.size()) {
            made += text[at];

            continue;
        }

        const char next = text[at + 1];

        if (next == '$') {
            made += '$';
            ++at;
        } else if (next == '&') {
            made += name.substr(found[0].from, found[0].upto - found[0].from);
            ++at;
        } else if (digit(next)) {
            std::size_t group = static_cast<std::size_t>(next - '0');
            std::size_t taken = 1;

            if (at + 2 < text.size() && digit(text[at + 2]) && group * 10 + static_cast<std::size_t>(text[at + 2] - '0') < found.size()) {
                group = group * 10 + static_cast<std::size_t>(text[at + 2] - '0');
                taken = 2;
            }

            if (group < found.size()) made += name.substr(found[group].from, found[group].upto - found[group].from);

            at += taken;
        } else {
            made += '$';
        }
    }

    return made;
}

// `name` with each find of `what` replaced as the rules say.
std::string replaced(const std::string& name, const Filter& what, const RenameRules& rules) {
    if (rules.find.empty()) return name;

    std::string made;
    std::size_t at = 0;

    for (const std::vector<Filter::Reach>& found : what.matches(name)) {
        made += name.substr(at, found[0].from - at);
        made += rules.pattern ? expanded(rules.replacement, name, found) : rules.replacement;
        at = found[0].upto;
    }

    return made + name.substr(at);
}

// The place in the counting of each entry of `one`, from 0: in the order of the card, files of one
// folder that differ in their extension alone (a film and its subtitles) sharing theirs.
std::vector<std::size_t> counted(const Renaming& one, bool windows) {
    std::map<std::string, std::size_t> places;
    std::vector<std::size_t> made;
    std::size_t next = 0;

    for (const tal::fs::Entry& entry : one.entries) {
        const std::string name{entry.where.name()};
        const bool folder = foldered(entry);
        const std::string stem = name.substr(0, name.size() - ending_of(name, folder).size());
        const auto [place, fresh] = places.try_emplace(entry.where.parent().text() + (folder ? "//" : "/") + told_apart(stem, windows), next);

        if (fresh) ++next;

        made.push_back(place->second);
    }

    return made;
}

}

// Why the rules cannot be followed, or nothing: a mask that cannot be taken apart, an expression
// that does not compile, or a counter that is not in numbers.
std::string rules_fault(const RenameRules& rules) {
    if (const Mask mask = taken_apart(rules.mask); !mask.fault.empty()) return mask.fault;

    if (!rules.find.empty())
        if (const auto fault = finder(rules).fault()) return fault_said(*fault);

    const std::optional<long long> digits = number_of(rules.digits);

    const auto counting = [](const std::string& text) {
        constexpr long long most = 1'000'000'000'000;
        const std::optional<long long> value = number_of(text);

        return value && *value >= -most && *value <= most;
    };

    if (!counting(rules.start) || !counting(rules.step) || !digits || *digits < 1 || *digits > 20) return said::renaming::uncounted();

    return {};
}

// Why the renaming `one` cannot go on, or nothing: its rules (`rules_fault`), or a mask that asks
// what is known of the entries of an archive, each of which would have to be unpacked first.
std::string renaming_fault(const Renaming& one) {
    if (const std::string fault = rules_fault(one.rules); !fault.empty()) return fault;

    return one.archived && !facts_wanted(one.rules).empty() ? said::renaming::archived() : std::string{};
}

// What the mask of `rules` asks of each entry beyond its name and its date; nothing for a mask with
// a fault.
std::set<Fact> facts_wanted(const RenameRules& rules) {
    const Mask mask = taken_apart(rules.mask);
    std::set<Fact> made;

    if (!mask.fault.empty()) return made;

    for (const Part& part : mask.parts)
        if (part.kind == Part::Kind::fact) made.insert(part.fact);

    return made;
}

// The new name of each entry of `one`: the mask filled, then what is found in the name without its
// extension replaced, then the case of each. A name is wrong (`NewName::flaw`) when the system
// would not take it (on Windows, `windows`, more of them), when it comes twice in one folder, or
// when it belongs to an entry there that is not renamed. A name as it was is never wrong of itself.
// Where the mask asks what is known of an entry (`Renaming::facts`), one not read yet waits with its
// name as it was (`NewName::awaited`), and one that lacks it is wrong, or has the trouble met in
// reading it. Rules with a fault (`renaming_fault`) leave every name as it was.
std::vector<NewName> new_names(const Renaming& one, bool windows) {
    const RenameRules& rules = one.rules;
    std::vector<NewName> made;

    if (!renaming_fault(one).empty()) {
        for (const tal::fs::Entry& entry : one.entries) made.push_back(NewName{std::string{entry.where.name()}});

        return made;
    }

    const Mask mask = taken_apart(rules.mask);
    const bool asking = !facts_wanted(rules).empty();
    const Filter what = finder(rules);
    const std::vector<std::size_t> places = counted(one, windows);
    const long long start = *number_of(rules.start);
    const long long step = *number_of(rules.step);
    const auto digits = static_cast<std::size_t>(*number_of(rules.digits));
    std::map<std::string, std::size_t> given;
    std::set<std::string> leaving;

    const auto key = [windows](const tal::Path& folder, std::string_view name) { return folder.text() + "/" + told_apart(name, windows); };

    for (std::size_t at = 0; at < one.entries.size(); ++at) {
        const tal::fs::Entry& entry = one.entries[at];
        const std::string name{entry.where.name()};
        const bool folder = foldered(entry);
        const std::string ending = ending_of(name, folder);
        const Facts* facts = asking && at < one.facts.size() && one.facts[at] ? &*one.facts[at] : nullptr;
        std::string filled;
        std::string missing;

        // What is known of the entry is not read yet.
        if (asking && facts == nullptr) {
            NewName waiting{name};

            waiting.awaited = true;
            ++given[key(entry.where.parent(), name)];
            leaving.insert(key(entry.where.parent(), name));
            made.push_back(std::move(waiting));

            continue;
        }

        for (const Part& part : mask.parts) {
            switch (part.kind) {
                case Part::Kind::text: filled += part.text; break;
                case Part::Kind::name: filled += cut_of(name.substr(0, name.size() - ending.size()), part); break;
                case Part::Kind::extension: filled += ending; break;
                case Part::Kind::counter: filled += padded(start + step * static_cast<long long>(places[at]), digits); break;
                case Part::Kind::date: filled += dated(local_of(entry.modified), part.text); break;
                case Part::Kind::folder: filled += cut_of(std::string{entry.where.parent().name()}, part); break;
                case Part::Kind::fact:
                    if (const std::optional<std::string> value = told(part, *facts)) filled += *value;
                    else missing += (missing.empty() ? "" : ", ") + fact_said(part.fact);

                    break;
            }
        }

        const bool ended = !mask.parts.empty() && mask.parts.back().kind == Part::Kind::extension;
        const std::string tail = ended ? ending : ending_of(filled, folder);

        filled = recased(replaced(filled.substr(0, filled.size() - tail.size()), what, rules), rules.name) + recased(tail, rules.extension);

        NewName next{filled};

        next.changed = filled != name;

        if (next.changed)
            if (const std::optional<std::string> wrong = flaw(filled, windows)) next.flaw = *wrong;

        if (!missing.empty()) next.flaw = facts->trouble.empty() ? said::renaming::missing(missing) : facts->trouble;

        ++given[key(entry.where.parent(), filled)];
        leaving.insert(key(entry.where.parent(), name));
        made.push_back(std::move(next));
    }

    std::set<std::string> staying;

    for (const auto& [folder, names] : one.held)
        for (const std::string& name : names)
            if (const std::string held = key(tal::Path{folder}, name); !leaving.contains(held)) staying.insert(held);

    for (std::size_t at = 0; at < made.size(); ++at) {
        const std::string held = key(one.entries[at].where.parent(), made[at].name);

        if (!made[at].flaw.empty()) continue;

        if (given[held] > 1) made[at].flaw = said::sending::repeated();
        else if (made[at].changed && staying.contains(held)) made[at].flaw = said::renaming::taken();
    }

    return made;
}

// Whether the names `names` of `one` may be given: the rules in order, what the folders hold known,
// no name wrong and one at least changed.
bool renamable(const Renaming& one, const std::vector<NewName>& names) {
    return !one.reading && renaming_fault(one).empty() && std::none_of(names.begin(), names.end(), [](const NewName& name) { return !name.flaw.empty() || name.awaited; }) &&
           std::any_of(names.begin(), names.end(), [](const NewName& name) { return name.changed; });
}

// What the line of the renaming says beside its mask: what is wrong with the rules, how many entries
// are read of those asked about, how many names
// are wrong, or how many are new.
std::string renaming_summed(const Renaming& one, const std::vector<NewName>& names) {
    if (const std::string fault = renaming_fault(one); !fault.empty()) return fault;

    if (const auto awaited = static_cast<std::size_t>(std::count_if(names.begin(), names.end(), [](const NewName& name) { return name.awaited; })); awaited > 0)
        return said::renaming::reading(std::to_string(names.size() - awaited), std::to_string(names.size()));

    if (one.reading) return said::sending::checking();

    const auto wrong = static_cast<std::size_t>(std::count_if(names.begin(), names.end(), [](const NewName& name) { return !name.flaw.empty(); }));
    const auto fresh = static_cast<std::size_t>(std::count_if(names.begin(), names.end(), [](const NewName& name) { return name.changed; }));

    if (wrong > 0) return said::renaming::conflicts(wrong, std::to_string(wrong));

    return fresh == 0 ? said::renaming::unchanged() : said::renaming::fresh(fresh, std::to_string(fresh));
}

// What the rows say of `names`: each new name, in the tone of a fresh one, of a wrong one (with
// why), or faint when it stays as it was.
std::vector<Outcome> renaming_outcomes(const std::vector<NewName>& names) {
    std::vector<Outcome> made;

    for (const NewName& one : names) {
        if (!one.flaw.empty()) made.push_back(Outcome{one.name + "  ✕ " + one.flaw, one.name, Tone::bad});
        else made.push_back(Outcome{one.name, one.name, one.changed ? Tone::fresh : Tone::pending});
    }

    return made;
}

// The steps that give `names` to the entries of `one`, in an order in which none finds its name
// taken: what lies deeper first (a folder and an entry in it may both be renamed), a name let go
// before it is given to another, and where names go round (a to b and b to a), one entry waiting
// meanwhile under a passing name (`passing_name`); the steps of one such round share the number of
// their ring, from 1. Names that stay have no step.
std::vector<RenameStep> rename_steps(const Renaming& one, const std::vector<NewName>& names, bool windows) {
    struct Move {
        tal::Path from;
        tal::Path to;
        std::size_t depth;
        bool done = false;
    };

    std::vector<Move> moves;
    std::set<std::string> known;
    const auto key = [windows](const tal::Path& where) { return where.parent().text() + "/" + told_apart(where.name(), windows); };

    for (std::size_t at = 0; at < one.entries.size() && at < names.size(); ++at) {
        if (!names[at].changed) continue;

        const tal::Path& from = one.entries[at].where;
        const std::string whole = from.text();

        moves.push_back(Move{from, from.parent() / names[at].name, static_cast<std::size_t>(std::count(whole.begin(), whole.end(), '/'))});
        known.insert(names[at].name);
    }

    for (const auto& [folder, held] : one.held) known.insert(held.begin(), held.end());

    std::stable_sort(moves.begin(), moves.end(), [](const Move& left, const Move& right) { return left.depth > right.depth; });

    std::map<std::string, std::size_t> leaving;

    for (std::size_t at = 0; at < moves.size(); ++at) leaving.emplace(key(moves[at].from), at);

    // The move that must go before the move `at`: that of the entry whose name it takes.
    const auto awaited = [&](std::size_t at) -> std::optional<std::size_t> {
        const auto found = leaving.find(key(moves[at].to));

        return found == leaving.end() || found->second == at || moves[found->second].done ? std::nullopt : std::optional<std::size_t>{found->second};
    };

    std::vector<RenameStep> made;
    std::size_t rings = 0;
    std::size_t passed = 0;

    for (std::size_t first = 0; first < moves.size(); ++first) {
        if (moves[first].done) continue;

        std::vector<std::size_t> chain{first};
        bool round = false;

        for (std::optional<std::size_t> next = awaited(first); next && chain.size() <= moves.size(); next = awaited(*next)) {
            if (*next == first) {
                round = true;

                break;
            }

            chain.push_back(*next);
        }

        if (!round) {
            for (auto at = chain.rbegin(); at != chain.rend(); ++at) {
                made.push_back(RenameStep{moves[*at].from, moves[*at].to});
                moves[*at].done = true;
            }

            continue;
        }

        std::string waited;

        do waited = std::string{passing} + std::to_string(++passed);
        while (known.contains(waited));

        const tal::Path waiting = moves[first].from.parent() / waited;

        ++rings;
        made.push_back(RenameStep{moves[first].from, waiting, rings});

        for (auto at = chain.rbegin(); at != chain.rend() && *at != first; ++at) {
            made.push_back(RenameStep{moves[*at].from, moves[*at].to, rings});
            moves[*at].done = true;
        }

        made.push_back(RenameStep{waiting, moves[first].to, rings});
        moves[first].done = true;
    }

    return made;
}

// Whether `name` is one an entry goes under only while names change places.
bool passing_name(std::string_view name) { return name.starts_with(passing); }

// How many digits a counter needs to number `many` entries from 1.
std::string first_digits(std::size_t many) { return std::to_string(std::to_string(many).size()); }

// The choices of the case of a name, or of an extension (`extension`, which is one word), in the
// order of `Casing`.
std::vector<std::string> casings_said(bool extension) {
    std::vector<std::string> made{said::renaming::kept(), said::renaming::lower(), said::renaming::upper()};

    if (!extension) {
        made.push_back(said::renaming::first());
        made.push_back(said::renaming::words());
    }

    return made;
}

// The fields a mask may have, each with what it stands for.
std::vector<MaskField> mask_fields() {
    return {MaskField{"[N]", said::renaming::field_name()},   MaskField{"[N1-5]", said::renaming::field_range()}, MaskField{"[E]", said::renaming::field_extension()},
            MaskField{"[C]", said::renaming::field_counter()}, MaskField{"[D]", said::renaming::field_date()},     MaskField{said::renaming::year_mask(), said::renaming::field_year()},
            MaskField{"[P]", said::renaming::field_folder()}};
}

// The fields of what is known of an entry, by the kind of file that has them, each as a mask has it
// and with an example of what it gives where its word does not tell.
std::vector<MaskGroup> mask_groups() {
    const auto field = [](Fact one, const std::string& how = {}, std::string example = {}) { return MaskField{"[" + fact_said(one) + how + "]", std::move(example)}; };
    const std::string stamp = said::renaming::stamp_mask();

    return {MaskGroup{said::renaming::music(),
                      {field(Fact::track, {}, "07"), field(Fact::track, ":1", "7"), field(Fact::title), field(Fact::artist), field(Fact::artist, "|" + said::renaming::unknown_artist(), said::renaming::instead()),
                       field(Fact::album), field(Fact::album_artist), field(Fact::year), field(Fact::disc), field(Fact::genre)}},
            MaskGroup{said::renaming::photos(), {field(Fact::taken, {}, "2026-08-14"), field(Fact::taken, ":" + stamp, "2026-08-14 090507"), field(Fact::camera)}},
            MaskGroup{said::renaming::films(),
                      {field(Fact::title), field(Fact::year), field(Fact::season, {}, "01"), field(Fact::episode, {}, "07"), field(Fact::episode_title), field(Fact::resolution, {}, "1080p")}}};
}

}
