#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <vector>

#include "twa/plan.hpp"

namespace twa::shelf {

struct Serial {
    std::filesystem::path path;
    Identity show;
    bool home = false;
    std::vector<Part> parts;
    std::optional<Recognition> noted{};
};

struct Folder;

[[nodiscard]] bool serialish(const std::filesystem::path& folder, const Folder& inner);

[[nodiscard]] bool episodic(const Placement& one);

[[nodiscard]] std::optional<Serial> serial(const std::filesystem::path& path, const Library& on, const codecs::Xml& codec,
                                          const Recall* kept = nullptr, Listings* listings = nullptr);

[[nodiscard]] std::vector<Placement> gathered(std::vector<Serial> found, const Library& on, bool outside);

struct Frame {
    std::filesystem::path folder;
    Identity show;
    std::optional<Recognition> noted{};
    std::optional<int> season{};
};

[[nodiscard]] std::optional<Frame> frame_of(const Library& on, const std::filesystem::path& into, const codecs::Xml& codec);

[[nodiscard]] std::optional<Serial> framed(const std::filesystem::path& video, const Frame& frame);

[[nodiscard]] std::optional<Serial> framed_folder(const std::filesystem::path& folder, const Frame& frame);

[[nodiscard]] std::optional<Serial> sequence_framed(const std::vector<std::filesystem::path>& videos, const Frame& frame);

[[nodiscard]] bool framing(const Identity& show, const Frame& frame);

[[nodiscard]] std::vector<Placement> released(const Library& on, Placement& one, const std::map<int, int>& seasons);

struct Laid {
    std::filesystem::path to;
    std::vector<Step> steps;
    std::vector<Clash> clashes;
    std::vector<std::filesystem::path> strays{};
    std::vector<Contest> contests{};
};

void renumbered(Placement& one, const std::map<int, int>& seasons);

[[nodiscard]] Laid shelved(const Library& on, const Placement& one, const Identity& show);

struct Shelving {
    std::filesystem::path root;
    Layout layout = Layout::jellyfin;
    Realm realm = Realm::film;
    Identity show;
    std::filesystem::path from;
    std::vector<Part> parts;
    std::vector<Ruling> rulings;
    Laid laid;
};

[[nodiscard]] const Laid& remembered(const Library& on, Placement& one, const Identity& show);

struct Caption {
    std::filesystem::path at;
    std::vector<Card> cards;
};

[[nodiscard]] std::vector<Caption> captions(const Library& on, const Placement& one, const Identity& show, const Card& card);

[[nodiscard]] std::map<int, std::filesystem::path> season_posters_of(const Library& on, const Placement& one, const Identity& show);

[[nodiscard]] std::filesystem::path before_steps(const std::vector<Step>& steps, std::filesystem::path at);

[[nodiscard]] std::vector<Wrote> described(const Library& on, const Placement& one, const Identity& show, const Laid& laid);

}
