#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/xml.hpp"

#include "albums.hpp"
#include "sources.hpp"

namespace twa {

enum class NfoKind { movie, tvshow, episode, album, artist };

class Nfo {
public:
    explicit Nfo(NfoKind kind = NfoKind::movie);

    [[nodiscard]] static std::optional<Nfo> read(std::string_view text);

    [[nodiscard]] NfoKind kind() const { return kind_; }

    [[nodiscard]] std::string value(std::string_view tag) const;

    [[nodiscard]] std::vector<std::string> values(std::string_view tag) const;

    void set(std::string_view tag, const std::string& value);

    void set(std::string_view tag, const std::vector<std::string>& values);

    void add(std::string_view tag, const std::vector<std::pair<std::string, std::string>>& fields);

    [[nodiscard]] std::vector<Identity> identities() const;

    void set_identity(const Identity& known);

    [[nodiscard]] std::string written() const;

private:
    [[nodiscard]] tal::xml::Node& make_top();

    [[nodiscard]] const tal::xml::Node* top_or_none() const;

    NfoKind kind_;
    tal::xml::Document document_;
};

[[nodiscard]] std::string_view nfo_root(NfoKind kind);

[[nodiscard]] std::vector<std::string> listed(std::string_view text);

[[nodiscard]] std::string joined(const std::vector<std::string>& values);

[[nodiscard]] std::vector<Identity> identities_of(std::string_view nfo);

[[nodiscard]] std::vector<Identity> identities_named(std::string_view name);

[[nodiscard]] Nfo album_nfo(const AlbumRelease& one);

[[nodiscard]] Nfo artist_nfo(const std::string& name, const std::string& id);

}
