#include "photos.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <system_error>
#include <utility>
#include <variant>

namespace twa {

namespace {

using tal::meta::Scheme;

// Where each field of a photo stands, as the Metadata Working Group pairs EXIF, XMP and IPTC: the
// keys read in this order, and removed together when the field is cleared.
struct Place {
    PhotoField field;
    std::string_view name;
    std::array<std::pair<Scheme, std::string_view>, 4> keys;
};

constexpr std::array<Place, 7> places{{
    {PhotoField::taken, "taken", {{{Scheme::exif, "Exif.Photo.DateTimeOriginal"}, {Scheme::xmp, "Xmp.photoshop.DateCreated"}, {Scheme::iptc, "Iptc.Application2.DateCreated"}, {Scheme::iptc, "Iptc.Application2.TimeCreated"}}}},
    {PhotoField::caption, "caption", {{{Scheme::exif, "Exif.Image.ImageDescription"}, {Scheme::xmp, "Xmp.dc.description"}, {Scheme::iptc, "Iptc.Application2.Caption"}, {Scheme::exif, ""}}}},
    {PhotoField::keywords, "keywords", {{{Scheme::xmp, "Xmp.dc.subject"}, {Scheme::iptc, "Iptc.Application2.Keywords"}, {Scheme::exif, ""}, {Scheme::exif, ""}}}},
    {PhotoField::rating, "rating", {{{Scheme::xmp, "Xmp.xmp.Rating"}, {Scheme::exif, ""}, {Scheme::exif, ""}, {Scheme::exif, ""}}}},
    {PhotoField::author, "author", {{{Scheme::exif, "Exif.Image.Artist"}, {Scheme::xmp, "Xmp.dc.creator"}, {Scheme::iptc, "Iptc.Application2.Byline"}, {Scheme::exif, ""}}}},
    {PhotoField::copyright, "copyright", {{{Scheme::exif, "Exif.Image.Copyright"}, {Scheme::xmp, "Xmp.dc.rights"}, {Scheme::iptc, "Iptc.Application2.Copyright"}, {Scheme::exif, ""}}}},
    {PhotoField::orientation, "orientation", {{{Scheme::exif, "Exif.Image.Orientation"}, {Scheme::xmp, "Xmp.tiff.Orientation"}, {Scheme::exif, ""}, {Scheme::exif, ""}}}},
}};

// The place of `field`.
const Place& place_of(PhotoField field) { return *std::find_if(places.begin(), places.end(), [field](const Place& one) { return one.field == field; }); }

// The texts of the first key of `field` that `one` holds, in the order of its fields.
std::vector<std::string> texts_of(const tal::meta::Description& one, PhotoField field) {
    for (const auto& [scheme, key] : place_of(field).keys) {
        if (key.empty()) continue;

        std::vector<std::string> found;

        for (const tal::meta::Field& held : one.fields) {
            if (held.scheme != scheme || held.key != key) continue;

            if (const auto* text = std::get_if<std::string>(&held.value)) found.push_back(*text);
            else found.push_back(std::to_string(std::get<std::int64_t>(held.value)));
        }

        if (!found.empty()) return found;
    }

    return {};
}

}

// The text a photo `one` holds for `field` (the time it was taken as ISO 8601, the caption, the
// author, the copyright, the rating as a number, the keywords joined by ", "), or none.
std::optional<std::string> photo_text(const tal::meta::Description& one, PhotoField field) {
    if (field == PhotoField::taken) return one.photo && !one.photo->taken.empty() ? std::optional<std::string>{one.photo->taken} : std::nullopt;

    if (field == PhotoField::orientation) return one.photo ? std::optional<std::string>{std::to_string(one.photo->orientation)} : std::nullopt;

    const std::vector<std::string> found = texts_of(one, field);

    if (found.empty()) return std::nullopt;

    std::string made;

    for (const std::string& text : found) made += (made.empty() ? "" : ", ") + text;

    return made;
}

// The keywords of a photo `one`, in order.
std::vector<std::string> photo_keywords(const tal::meta::Description& one) { return texts_of(one, PhotoField::keywords); }

// The rating of a photo `one` (-1, rejected, to 5), or none.
std::optional<std::int64_t> photo_rating(const tal::meta::Description& one) {
    const std::optional<std::string> text = photo_text(one, PhotoField::rating);
    std::int64_t made = 0;

    if (!text) return std::nullopt;

    const auto [end, fault] = std::from_chars(text->data(), text->data() + text->size(), made);

    if (fault != std::errc{} || end != text->data() + text->size() || made < -1 || made > 5) return std::nullopt;

    return made;
}

// What the photo `one` holds of the fields `after` sets or clears: their values, or, for those it
// does not hold, the fields to clear, so that writing it gives the photo back as it was.
PhotoMeta photo_before(const tal::meta::Description& one, const PhotoMeta& after) {
    PhotoMeta made;
    const tal::meta::Edit& wanted = after.set;
    const auto asked = [&after](PhotoField field) { return std::find(after.cleared.begin(), after.cleared.end(), field) != after.cleared.end(); };
    const auto text = [&](PhotoField field, std::optional<std::string>& into) {
        if (const std::optional<std::string> held = photo_text(one, field)) into = *held;
        else made.cleared.push_back(field);
    };

    if (wanted.orientation || asked(PhotoField::orientation)) made.set.orientation = one.photo ? one.photo->orientation : std::uint8_t{1};

    if (wanted.taken || asked(PhotoField::taken)) text(PhotoField::taken, made.set.taken);

    if (wanted.description || asked(PhotoField::caption)) text(PhotoField::caption, made.set.description);

    if (wanted.creator || asked(PhotoField::author)) text(PhotoField::author, made.set.creator);

    if (wanted.copyright || asked(PhotoField::copyright)) text(PhotoField::copyright, made.set.copyright);

    if (wanted.keywords || asked(PhotoField::keywords)) {
        if (std::vector<std::string> words = photo_keywords(one); !words.empty()) made.set.keywords = std::move(words);
        else made.cleared.push_back(PhotoField::keywords);
    }

    if (wanted.rating || asked(PhotoField::rating)) {
        if (const std::optional<std::int64_t> rating = photo_rating(one)) made.set.rating = rating;
        else made.cleared.push_back(PhotoField::rating);
    }

    return made;
}

// The changes that remove the fields `cleared` from a photo, from EXIF, XMP and IPTC.
std::vector<tal::meta::Change> clearing(const std::vector<PhotoField>& cleared) {
    std::vector<tal::meta::Change> made;

    for (const PhotoField field : cleared)
        for (const auto& [scheme, key] : place_of(field).keys)
            if (!key.empty()) made.push_back(tal::meta::Change{scheme, std::string{key}, {}});

    return made;
}

// Writes `meta` into the photo at `where` through `files`: the fields it sets, then those it clears
// removed.
tal::Task<void> write_photo(tal::Path where, PhotoMeta meta, tal::Port<tal::fs::Files> files) {
    tal::Task<void> writing = tal::meta::write_edit(std::move(where), meta.set, clearing(meta.cleared), std::move(files));

    co_await std::move(writing);
}

// The orientation of EXIF after a photo shown as `orientation` (1 to 8) is turned by a right angle,
// to the right or to the left: 1, 6, 3, 8 in turn, and the mirrored ones 2, 7, 4, 5; anything else
// counts as 1.
std::uint8_t turned(std::uint8_t orientation, bool right) {
    constexpr std::array<std::uint8_t, 4> plain{1, 6, 3, 8};
    constexpr std::array<std::uint8_t, 4> mirrored{2, 7, 4, 5};
    const auto& ring = std::find(mirrored.begin(), mirrored.end(), orientation) != mirrored.end() ? mirrored : plain;
    const auto at = std::find(ring.begin(), ring.end(), orientation);
    const std::size_t here = at == ring.end() ? 0 : static_cast<std::size_t>(at - ring.begin());

    return ring[(here + (right ? 1 : 3)) % 4];
}

// The name of `field` as the journal keeps it.
std::string_view photo_field_name(PhotoField field) { return place_of(field).name; }

// The field of the name `name`, or none.
std::optional<PhotoField> photo_field_named(std::string_view name) {
    for (const Place& one : places)
        if (one.name == name) return one.field;

    return std::nullopt;
}

}
