#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/inset.hpp"
#include "talcite/modal.hpp"
#include "talcite/modals.hpp"
#include "talcite/tick.hpp"
#include "twa/hooked.hpp"
#include "twa/lang.hpp"
#include "hotkey.hpp"

namespace twa::ui {

void spare(talcite::ui::Modal& one);

[[nodiscard]] talcite::ui::Hook escapable(talcite::ui::Modal& one);

[[nodiscard]] talcite::ui::Hook helpful(talcite::ui::Modal& one, std::string section);

[[nodiscard]] talcite::ui::Modals* layered(talcite::ui::Node& one);

template <typename Window>
std::shared_ptr<talcite::ui::Button> buttoned_as(Window& one, const char* section, const char* key) {
    const Lang& said = Lang::instance();

    const std::shared_ptr<talcite::ui::Button> made = one.buttons().add(said.get(section, key, "text"));

    hotkeyed(made->keys(), said.get(section, key, "key"));

    return made;
}

struct Boxed {
    std::shared_ptr<Hooked<talcite::ui::Form>> form;
    std::shared_ptr<talcite::ui::Button> ok;
    std::shared_ptr<talcite::ui::Button> cancel;
};

struct Okayed {
    std::shared_ptr<talcite::ui::Button> ok;
    std::shared_ptr<talcite::ui::Button> cancel;
    Hooks heard;
};

[[nodiscard]] Okayed okayed(talcite::ui::Form& form, const Lang& said);

struct Acted {
    std::shared_ptr<talcite::ui::Button> act;
    std::shared_ptr<talcite::ui::Button> leave;
    Hooks heard;
};

[[nodiscard]] Acted acted(talcite::ui::Form& form, std::shared_ptr<talcite::ui::Button> act,
                          std::shared_ptr<talcite::ui::Button> leave, std::shared_ptr<talcite::ui::Node> status);

[[nodiscard]] std::shared_ptr<talcite::ui::Button> keyed(const Lang& said, const char* section, const char* key);

[[nodiscard]] std::shared_ptr<talcite::ui::Inset> padded(std::shared_ptr<talcite::ui::Node> inside, int top);

[[nodiscard]] Boxed boxed(const Lang& said, const std::string& title);

[[nodiscard]] std::shared_ptr<talcite::ui::Tick> ticked(const Lang& said, const char* section, const char* key,
                                                        bool on);

}
