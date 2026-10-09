#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/mailbox.hpp"
#include "twa/shelf.hpp"

namespace twa::share {

enum class Course : std::uint8_t { offered, proposed, agreed };

struct Box {
    std::string id;
    std::string kin;
    std::string name;
    std::filesystem::path here;
    mail::Kind kind = mail::Kind::sending;
    std::vector<shelf::Media> media;
    Course course = Course::offered;
    bool news = false;
    std::string trouble;

    friend bool operator==(const Box&, const Box&) = default;
};

[[nodiscard]] std::string_view named(Course one);

[[nodiscard]] mail::Kind mirrored(mail::Kind one);

[[nodiscard]] std::string box_id();

[[nodiscard]] std::filesystem::path staging_in(const std::filesystem::path& here, const std::string& id);

[[nodiscard]] std::filesystem::path staging_of(const Box& one);

[[nodiscard]] mail::Mailbox mailbox_of(const Box& one);

[[nodiscard]] talcite::json::Value described(const Box& one);

[[nodiscard]] std::optional<Box> box_of(const talcite::json::Value& one);

[[nodiscard]] talcite::Promise<std::vector<Box>> recalled_boxes(std::filesystem::path folder, codecs::Json json);

[[nodiscard]] talcite::Promise<void> kept_boxes(std::filesystem::path folder, codecs::Json json, std::vector<Box> these);

}
