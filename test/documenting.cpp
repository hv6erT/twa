#include <chrono>
#include <cstddef>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/docs.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/image.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/leaves.hpp"
#include "tal/path.hpp"
#include "tal/pixels.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/task.hpp"
#include "tal/trouble.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "documents.hpp"
#include "preview.hpp"
#include "said.hpp"
#include "skins.hpp"

// The preview of documents and media: a PDF by its pages drawn, or by their text where no engine
// draws them, gone through by pages, zoomed, its words found; a song by its cover and what it is.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::DocumentView;
using twa::PreviewCard;
using twa::PreviewView;
using twa::Showing;
using twa::trial::Desk;

// A PDF of the pages `texts`, each its text in Helvetica, a line under the other where it breaks,
// with its table of where the objects are.
std::string pdf_of(const std::vector<std::string>& texts) {
    std::string made = "%PDF-1.7\n";
    std::vector<std::size_t> at;
    const auto object = [&](const std::string& body) {
        at.push_back(made.size());
        made += std::to_string(at.size()) + " 0 obj\n" + body + "\nendobj\n";
    };
    std::string kids;

    for (std::size_t one = 0; one < texts.size(); ++one) kids += std::to_string(4 + 2 * one) + " 0 R ";

    object("<< /Type /Catalog /Pages 2 0 R >>");
    object("<< /Type /Pages /Kids [" + kids + "] /Count " + std::to_string(texts.size()) + " >>");
    object("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>");

    for (std::size_t one = 0; one < texts.size(); ++one) {
        std::string content;
        int y = 760;

        for (std::size_t from = 0; from <= texts[one].size(); y -= 24) {
            const std::size_t to = std::min(texts[one].find('\n', from), texts[one].size());

            content += "BT /F1 12 Tf 72 " + std::to_string(y) + " Td (" + texts[one].substr(from, to - from) + ") Tj ET\n";
            from = to + 1;
        }

        object("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R >> >> /Contents " + std::to_string(5 + 2 * one) + " 0 R >>");
        object("<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "\nendstream");
    }

    const std::size_t table = made.size();
    char line[32] = {};

    made += "xref\n0 " + std::to_string(at.size() + 1) + "\n0000000000 65535 f \n";

    for (const std::size_t one : at) {
        (void)std::snprintf(line, sizeof line, "%010zu 00000 n \n", one);
        made += line;
    }

    made += "trailer\n<< /Size " + std::to_string(at.size() + 1) + " /Root 1 0 R >>\nstartxref\n" + std::to_string(table) + "\n%%EOF\n";

    return made;
}

// An MP3 of one silent frame under an ID3v2.3 tag with the title `title` and the cover `cover`.
std::string song_of(std::string_view title, const tal::Bytes& cover) {
    const auto frame = [](std::string_view id, const std::string& body) {
        const auto size = static_cast<std::uint32_t>(body.size());
        std::string made{id};

        for (const int shift : {24, 16, 8, 0}) made += static_cast<char>((size >> shift) & 0xFFU);

        return made + std::string(2, '\0') + body;
    };
    std::string picture = std::string(1, '\0') + "image/png" + std::string(1, '\0') + "\x03" + std::string(1, '\0');

    for (const std::byte one : cover) picture += static_cast<char>(one);

    const std::string frames = frame("TIT2", std::string(1, '\0') + std::string{title}) + frame("APIC", picture);
    const auto size = static_cast<std::uint32_t>(frames.size());
    std::string made = "ID3";

    made += '\x03';
    made += '\0';
    made += '\0';

    for (const int shift : {21, 14, 7, 0}) made += static_cast<char>((size >> shift) & 0x7FU);

    made += frames;

    std::string mpeg(417, '\0');

    mpeg[0] = '\xFF';
    mpeg[1] = '\xFB';
    mpeg[2] = '\x90';
    mpeg[3] = '\x00';

    return made + mpeg + mpeg;
}

// A renderer of PDF without an engine, which refuses every document as tal does when it is built
// without one.
class Engineless final : public tal::docs::Renderer {
public:
    [[nodiscard]] std::string_view name() const override { return "engineless"; }

    // Whether `head` begins a PDF.
    [[nodiscard]] bool takes(std::span<const std::byte> head) const override { return head.size() >= 5 && std::string_view{reinterpret_cast<const char*>(head.data()), 5} == "%PDF-"; }

    // Refuses, for want of an engine.
    [[nodiscard]] tal::Task<std::shared_ptr<tal::docs::Document>> opened(std::shared_ptr<tal::meta::Reader>, std::string) override {
        throw tal::Trouble{tal::Kind::unsupported, "No engine draws PDF here."};

        co_return nullptr;
    }
};

// The pages of a scripted document, the letters of its page `held` coming only once `let` is
// settled, those of its page `broken` failing as broken.
class Holding final : public tal::docs::Document {
public:
    // Over `inner`.
    Holding(std::shared_ptr<tal::docs::Document> inner, std::size_t held, tal::Pending<void> let, std::size_t broken)
        : inner_(std::move(inner)), held_(held), let_(std::move(let)), broken_(broken) {}

    // The pages of the scripted document.
    [[nodiscard]] const std::vector<tal::docs::Page>& pages() const override { return inner_->pages(); }

    // The page as the scripted document renders it.
    tal::Task<tal::media::Pixels> rendered(std::size_t page, tal::media::Size size, tal::docs::Region region) override {
        tal::Task<tal::media::Pixels> drawing = inner_->rendered(page, size, region);

        co_return co_await std::move(drawing);
    }

    // The letters of the page `page` as the scripted document gives them, those of the held page
    // once let.
    tal::Task<std::vector<tal::docs::Letter>> letters(std::size_t page) override {
        if (page == broken_) throw tal::Trouble{tal::Kind::broken, "The page is torn."};

        if (page == held_) {
            tal::Task<void> waiting = let_.task();

            co_await std::move(waiting);
        }

        tal::Task<std::vector<tal::docs::Letter>> reading = inner_->letters(page);

        co_return co_await std::move(reading);
    }

private:
    std::shared_ptr<tal::docs::Document> inner_;
    std::size_t held_;
    tal::Pending<void> let_;
    std::size_t broken_;
};

// The scripted renderer `inner`, whose documents hold the letters of the page `held` until `let`
// and fail those of the page `broken`.
class Holder final : public tal::docs::Renderer {
public:
    // Over `inner`.
    Holder(std::shared_ptr<tal::docs::ScriptedRenderer> inner, std::size_t held, tal::Pending<void> let, std::size_t broken)
        : inner_(std::move(inner)), held_(held), let_(std::move(let)), broken_(broken) {}

    [[nodiscard]] std::string_view name() const override { return "holder"; }

    // Whatever the scripted renderer takes.
    [[nodiscard]] bool takes(std::span<const std::byte> head) const override { return inner_->takes(head); }

    // The scripted document, its letters held.
    [[nodiscard]] tal::Task<std::shared_ptr<tal::docs::Document>> opened(std::shared_ptr<tal::meta::Reader> from, std::string password) override {
        tal::Task<std::shared_ptr<tal::docs::Document>> opening = inner_->opened(std::move(from), std::move(password));
        std::shared_ptr<tal::docs::Document> made = co_await std::move(opening);

        co_return std::make_shared<Holding>(std::move(made), held_, let_, broken_);
    }

private:
    std::shared_ptr<tal::docs::ScriptedRenderer> inner_;
    std::size_t held_;
    tal::Pending<void> let_;
    std::size_t broken_;
};

// The letters `text` on one line `top` down a page, each an eighth of the width, from an eighth in.
std::vector<tal::docs::Letter> line_of(std::u32string_view text, double top) {
    std::vector<tal::docs::Letter> made;

    for (std::size_t at = 0; at < text.size(); ++at) made.push_back(tal::docs::Letter{text[at], tal::docs::Region{0.125 * static_cast<double>(at + 1), top, 0.125, 0.0625}});

    return made;
}

// A preview of the file `where` on the disk of `desk` drawn on `scene` in twa's first skin, on the
// ground of a workspace, drawn by `renderer`.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::string_view where, std::shared_ptr<tal::docs::Renderer> renderer) : document(scene.time()) {
        card = std::make_shared<PreviewCard>(tal::Port<tal::fs::Files>{desk.memory}, tal::wait(desk.loop, desk.memory->look(Path{std::string{where}})));
        card->set_renderer(std::move(renderer));
        tal::Column& ground = document.children().add<tal::Column>();

        ground.add_class("workspace");
        view = &static_cast<PreviewView&>(ground.children().add(card->viewed()));
        view->set_share(tal::Share{1, 0});
        document.set_sheet(twa::Skins{}.named(twa::first_skin).sheet);
        scene.show(document);
        settle(desk, scene);
        UNTIL(desk.loop, view->showing() != Showing::nothing);
        settle(desk, scene);
        view->focus_in();
        settle(desk, scene);
    }

    // Settles the loop of `desk` and then the scene.
    static void settle(Desk& desk, Scene& scene) {
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The view of the document shown.
    [[nodiscard]] DocumentView& shown() const { return dynamic_cast<DocumentView&>(*(*view->children().begin()).children().begin()); }

    tal::Document document;
    std::shared_ptr<PreviewCard> card;
    PreviewView* view = nullptr;
};

}

// A PDF whose pages an engine draws: the first in the view, its number and the zoom at the foot.
// Ctrl+G asks for a page and goes there (the last for one beyond); + zooms in, 0 back; Ctrl+F finds
// words in the text of the pages as they are typed, the page of each place shown in turn, Enter on
// to the next, Shift+Enter back, the count at the foot; Esc gives up the question.
TRIAL("Preview: a PDF by its pages, a page to go to, the zoom, words found") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};

    desk.write_file("/home/plan.pdf", pdf_of({"Alfa beta", "beta gamma", "delta beta"}));

    Shown shown{desk, scene, "/home/plan.pdf", std::make_shared<tal::docs::ScriptedRenderer>(std::vector<tal::docs::Page>{{612, 792}, {612, 792}, {612, 792}})};

    OUGHT(shown.view->showing() == Showing::document);

    DocumentView& pdf = shown.shown();

    OUGHT(pdf.leaves() != nullptr);
    SAME(pdf.pages(), std::size_t{3});
    SAME(*pdf.foot().text, twa::said::documents::page("1", "3") + " · " + twa::said::documents::zoom("100"));
    OUGHT(scene.where(twa::said::documents::keys_pages()).has_value());

    scene.press(Key{U'g', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    OUGHT(pdf.asking() != nullptr);
    OUGHT(scene.where(twa::said::documents::ask_page()).has_value());

    scene.type("9");
    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    OUGHT(pdf.asking() == nullptr);
    SAME(pdf.page(), std::size_t{2});
    SAME(*pdf.foot().text, twa::said::documents::page("3", "3") + " · " + twa::said::documents::zoom("100"));

    scene.press(Key{U'+'});
    Shown::settle(desk, scene);

    SAME(*pdf.foot().text, twa::said::documents::page("3", "3") + " · " + twa::said::documents::zoom("125"));

    scene.press(Key{U'0'});
    scene.press(Key{Code::home});
    scene.press(Key{U'f', Mods{.ctrl = true}});
    Shown::settle(desk, scene);
    scene.type("BETA");
    Shown::settle(desk, scene);

    SAME(pdf.findings().size(), std::size_t{3});
    SAME(pdf.finding(), std::optional<std::size_t>{0});
    SAME(pdf.page(), std::size_t{0});
    OUGHT(pdf.foot().text->find(twa::said::documents::found("1", "3")) != std::string::npos);

    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    SAME(pdf.page(), std::size_t{1});
    OUGHT(pdf.foot().text->find(twa::said::documents::found("2", "3")) != std::string::npos);

    scene.press(Key{Code::enter, Mods{.shift = true}});
    Shown::settle(desk, scene);

    SAME(pdf.page(), std::size_t{0});

    scene.type("x");
    Shown::settle(desk, scene);

    OUGHT(pdf.findings().empty());
    OUGHT(pdf.foot().text->find(twa::said::documents::none()) != std::string::npos);

    scene.press(Key{Code::escape});
    Shown::settle(desk, scene);

    OUGHT(pdf.asking() == nullptr);
    SAME(*pdf.foot().text, twa::said::documents::page("1", "3") + " · " + twa::said::documents::zoom("100"));

    scene.press(Key{U'f', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    SAME(*pdf.asking()->text, std::string{"BETAx"});

    auto locked = std::make_shared<tal::docs::ScriptedRenderer>();

    locked->password = "tajne";

    Scene other{{.screen = {80, 24}}};
    Shown shut{desk, other, "/home/plan.pdf", locked};

    UNTIL(desk.loop, shut.shown().ready());
    Shown::settle(desk, other);

    OUGHT(shut.shown().text() == nullptr && shut.shown().leaves() == nullptr);
    OUGHT(other.where(twa::said::documents::unread("").substr(0, 20)).has_value());
}

// Words found in drawn pages whose renderer tells their letters are lit where they stand, each
// place one light over its letters on a line (a letter of no box, as a line end, lighting nothing),
// the current one marked; the next place takes the mark. As the letters of more pages come, the
// current place stays and the view stays where it is (other words begin again from the page in the
// view); a page whose letters fail has no text, the others keep theirs. Esc puts the lights out;
// asking again finds the same, the letters read once.
TRIAL("Preview: words found in drawn pages lit where their letters stand") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};

    desk.write_file("/home/plan.pdf", pdf_of({"ab ab\nab", "ab", "ab"}));

    auto scripted = std::make_shared<tal::docs::ScriptedRenderer>(std::vector<tal::docs::Page>{{612, 792}, {612, 792}, {612, 792}});
    tal::Pending<void> let;

    std::vector<tal::docs::Letter> lines = line_of(U"ab ab", 0.125);

    lines.push_back(tal::docs::Letter{U' ', tal::docs::Region{0, 0, 0, 0}});

    for (const tal::docs::Letter& one : line_of(U"ab", 0.25)) lines.push_back(one);

    scripted->letters = {lines, line_of(U"ab", 0.5), line_of(U"ab", 0.5)};

    Shown shown{desk, scene, "/home/plan.pdf", std::make_shared<Holder>(scripted, 1, let, 2)};
    DocumentView& pdf = shown.shown();
    const tal::docs::Region first{0.125, 0.125, 0.25, 0.0625};
    const tal::docs::Region second{0.5, 0.125, 0.25, 0.0625};

    scene.press(Key{U'f', Mods{.ctrl = true}});
    Shown::settle(desk, scene);
    scene.type("AB");
    Shown::settle(desk, scene);

    const tal::docs::Region third{0.125, 0.25, 0.25, 0.0625};

    SAME(pdf.findings().size(), std::size_t{3});
    OUGHT(pdf.findings()[0].boxes == (std::vector<tal::docs::Region>{first}));
    OUGHT(pdf.leaves()->lights() == (std::vector<tal::Light>{{0, first, true}, {0, second, false}, {0, third, false}}));

    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    OUGHT(pdf.leaves()->lights() == (std::vector<tal::Light>{{0, first, false}, {0, second, true}, {0, third, false}}));

    let.settle();
    Shown::settle(desk, scene);

    SAME(pdf.findings().size(), std::size_t{4});
    SAME(pdf.finding(), std::optional<std::size_t>{1});
    SAME(pdf.page(), std::size_t{0});
    OUGHT(pdf.foot().text->find(twa::said::documents::found("2", "4")) != std::string::npos);
    OUGHT(pdf.leaves()->lights() ==
          (std::vector<tal::Light>{{0, first, false}, {0, second, true}, {0, third, false}, {1, tal::docs::Region{0.125, 0.5, 0.25, 0.0625}, false}}));

    pdf.asking()->text = std::string{"ab"};
    Shown::settle(desk, scene);

    SAME(pdf.finding(), std::optional<std::size_t>{0});

    pdf.asking()->text = std::string{"b a"};
    Shown::settle(desk, scene);

    SAME(pdf.findings().size(), std::size_t{2});
    OUGHT(pdf.findings()[0].boxes == (std::vector<tal::docs::Region>{{0.25, 0.125, 0.375, 0.0625}}));
    OUGHT(pdf.findings()[1].boxes == (std::vector<tal::docs::Region>{{0.625, 0.125, 0.125, 0.0625}, {0.125, 0.25, 0.125, 0.0625}}));

    scene.press(Key{Code::escape});
    Shown::settle(desk, scene);

    OUGHT(pdf.leaves()->lights().empty());

    scene.press(Key{U'f', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    SAME(pdf.findings().size(), std::size_t{2});
    SAME(pdf.leaves()->lights().size(), std::size_t{3});
}

// Where no engine draws the pages, their text shows under the line that says why, page after
// page; Ctrl+G goes to the text of a page, Ctrl+F lights each place found and goes to the current
// one. Bytes that are no PDF say that the document cannot be shown.
TRIAL("Preview: a PDF by the text of its pages, a page to go to, words lit") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};

    std::string many;

    for (int line = 0; line < 25; ++line) many += "\nline " + std::to_string(line);

    desk.write_file("/home/plan.pdf", pdf_of({"Alfa beta" + many, "beta gamma" + many, "delta" + many}));

    Shown shown{desk, scene, "/home/plan.pdf", std::make_shared<Engineless>()};
    DocumentView& pdf = shown.shown();

    UNTIL(desk.loop, pdf.ready());
    Shown::settle(desk, scene);

    OUGHT(pdf.text() != nullptr);
    SAME(pdf.pages(), std::size_t{3});
    OUGHT(scene.where("Alfa beta").has_value());
    OUGHT(scene.where(twa::said::documents::keys_text()).has_value());
    SAME(*pdf.foot().text, twa::said::documents::page("1", "3") + " · " + twa::said::documents::text());

    scene.press(Key{U'g', Mods{.ctrl = true}});
    Shown::settle(desk, scene);
    scene.type("9");
    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    SAME(pdf.page(), std::size_t{2});
    OUGHT(scene.where("delta").has_value());
    OUGHT(!scene.where("line 24").has_value());

    scene.press(Key{U'f', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    OUGHT(pdf.foot().text->find(twa::said::documents::none()) == std::string::npos);

    scene.type("beta");
    Shown::settle(desk, scene);

    SAME(pdf.findings().size(), std::size_t{2});
    SAME(pdf.findings()[1].page, std::size_t{1});
    OUGHT(pdf.findings()[0].range.from.byte < pdf.findings()[0].range.upto.byte);

    const std::optional<tal::Spot> lit = scene.where("beta");

    const std::optional<tal::Spot> plain = scene.where("Alfa");

    OUGHT(lit.has_value() && plain.has_value() && scene.at(*lit).look != scene.at(*plain).look);

    scene.press(Key{Code::escape});
    Shown::settle(desk, scene);

    const std::optional<tal::Spot> unlit = scene.where("beta");

    OUGHT(unlit.has_value() && scene.at(*unlit).look == scene.at(tal::Spot{unlit->x - 2, unlit->y}).look);

    desk.write_file("/home/broken.pdf", "%PDF-1.7\nnothing here\n");

    Scene other{{.screen = {80, 24}}};
    Shown broken{desk, other, "/home/broken.pdf", std::make_shared<Engineless>()};

    UNTIL(desk.loop, broken.shown().ready());
    Shown::settle(desk, other);

    OUGHT(broken.shown().pages() == 0);
    OUGHT(other.where(twa::said::documents::unread("").substr(0, 20)).has_value());
}

// The text of a PDF at its end, then given more room: laid out anew, the text tells `Scrolled`
// while it is laid out, when nothing may change yet; the foot says the page shown once the turn is
// over, as after a key.
TRIAL("Preview: the text of a PDF given more room, its page at the foot") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};

    std::string many;

    for (int line = 0; line < 25; ++line) many += "\nline " + std::to_string(line);

    desk.write_file("/home/plan.pdf", pdf_of({"Alfa beta" + many, "beta gamma" + many, "delta" + many}));

    Shown shown{desk, scene, "/home/plan.pdf", std::make_shared<Engineless>()};
    DocumentView& pdf = shown.shown();

    UNTIL(desk.loop, pdf.ready());
    Shown::settle(desk, scene);
    scene.press(Key{Code::end});
    Shown::settle(desk, scene);

    SAME(pdf.page(), std::size_t{2});
    SAME(*pdf.foot().text, twa::said::documents::page("3", "3") + " · " + twa::said::documents::text());

    scene.resize(tal::Size{80, 60});
    Shown::settle(desk, scene);

    SAME(*pdf.foot().text, twa::said::documents::page(std::to_string(pdf.page() + 1), "3") + " · " + twa::said::documents::text());
}

// A song shows its cover beside what it is; a file of the name of a song that holds none is shown
// as other bytes.
TRIAL("Preview: a song by its cover and what it is") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};
    const tal::media::Pixels dot{tal::media::Size{2, 2}, {tal::media::Still{tal::Bytes(16, std::byte{0x80}), {}}}};

    desk.write_file("/home/nokturn.mp3", song_of("Nokturny", tal::media::encoded(dot)));

    Shown shown{desk, scene, "/home/nokturn.mp3", std::make_shared<Engineless>()};

    OUGHT(shown.view->showing() == Showing::media);
    OUGHT(scene.where(twa::said::info::names::title() + ": Nokturny").has_value());
    OUGHT(!scene.where(twa::said::info::groups::sound() + ":").has_value());

    auto& media = dynamic_cast<twa::MediaView&>(*(*shown.view->children().begin()).children().begin());

    UNTIL(desk.loop, media.cover()->held());

    desk.write_file("/home/fake.mp3", std::string(64, '\0'));

    Scene other{{.screen = {80, 24}}};
    const Shown fake{desk, other, "/home/fake.mp3", std::make_shared<Engineless>()};

    OUGHT(fake.view->showing() == Showing::binary);
}
