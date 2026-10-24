#pragma once

#include <memory>
#include <optional>
#include <string>

#include "talcite/bytes.hpp"
#include "twa/card.hpp"
#include "twa/codecs.hpp"
#include "twa/convention.hpp"

namespace twa::shelf {

class Nfo {
public:
    explicit Nfo(codecs::Xml codec);

    ~Nfo();

    Nfo(const Nfo&) = delete;
    Nfo& operator=(const Nfo&) = delete;
    Nfo(Nfo&&) = delete;
    Nfo& operator=(Nfo&&) = delete;

    void bytes(const talcite::Bytes& given);

    [[nodiscard]] talcite::Bytes bytes() const;

    [[nodiscard]] std::optional<Kind> kind() const;

    [[nodiscard]] std::optional<Layout> layout() const;

    [[nodiscard]] std::string title() const;

    [[nodiscard]] bool mistitled() const;

    [[nodiscard]] bool present() const;

    [[nodiscard]] std::optional<int> year() const;

    [[nodiscard]] bool unnumbered() const;

    [[nodiscard]] Description description() const;

    void aim(int episode);

    void describe(const Card& card, Layout target);

    void drop(Trait trait);

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
