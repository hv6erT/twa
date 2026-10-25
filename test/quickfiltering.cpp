#include "twa/quickfilter.hpp"

#include <optional>
#include <string>

#include "twa/order.hpp"

#include "proving.hpp"

namespace {

// A filter from the Filter window: its own pattern, Files only, and a question to the card.
twa::ui::Filter windowed() {
    twa::ui::Filter made;

    made.pattern = "*.mkv";
    made.only = true;
    made.exact = true;
    made.rated = "PG";

    return made;
}

}

// The typed text is anywhere in a name, files and folders alike and case aside, and what the filter
// asks the card stays; Esc gets back the filter from before.
TRIAL("Quick filter: the text anywhere in a name, over the filter from before") {
    twa::ui::QuickFilter one;

    ought(!one.active());
    ought(!one.typed("a").has_value());

    one.start(windowed());

    ought(one.active());
    ought(one.text().empty());

    const std::optional<twa::ui::Filter> made = one.typed("ab");

    ought(made.has_value());
    same(made->pattern, std::string{"*ab*"});
    ought(!made->only && !made->exact);
    same(made->rated, std::string{"PG"});
    same(one.text(), std::string{"ab"});

    // Without text a pattern from the Filter window stays.
    same(one.typed("")->pattern, std::string{"*.mkv"});

    (void)one.typed("x");

    same(one.ended(), (std::optional<twa::ui::Filter>{windowed()}));
    ought(!one.active());
    ought(one.text().empty());
    ought(!one.ended().has_value());
}

// A quick filter kept from before starts with its text, so that it can be shortened or erased, and
// erasing it takes its pattern away.
TRIAL("Quick filter: one kept from before starts with its text, and erasing takes it away") {
    twa::ui::Filter kept;

    kept.pattern = "*a[;]b*";

    twa::ui::QuickFilter one;

    one.start(kept);

    same(one.text(), std::string{"a;b"});
    same(one.typed("")->pattern, std::string{});
}

// A pattern's signs stand for themselves in the quick filter's text, and only a pattern of that
// shape gives a text back.
TRIAL("Quick filter: phrased writes signs in brackets, phrase_of reads only that shape") {
    same(twa::ui::phrased("a;b*"), std::string{"*a[;]b[*]*"});
    same(twa::ui::phrase_of("*a[;]b[*]*"), (std::optional<std::string>{"a;b*"}));
    same(twa::ui::phrase_of("**"), (std::optional<std::string>{""}));
    ought(!twa::ui::phrase_of("*.mkv;*.avi").has_value());
    ought(!twa::ui::phrase_of("*a[x]*").has_value());
    ought(!twa::ui::phrase_of("a*").has_value());
    ought(!twa::ui::phrase_of("*").has_value());
}
