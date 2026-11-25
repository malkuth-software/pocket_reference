// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// Pocket Reference's pages on GUI.Forms' HelpBook: a Page
// (reference_document.hpp) as a help page model, and the figures it shows
// as the book's images. HelpBook lays the page out and paints it (tables,
// coloured code, find in page, cards, the hover event); the theme package
// colours its parts (help-book::part(signature) and the rest).
#include "reference_document.hpp"

#include <gui_forms/controls/help_book.hpp>
#include <gui_forms/help/help_page/help_page.hpp>
#include <gui_forms/image_list/image_list/image_list.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace pocket_reference {

// Whether the pack holds an image for a figure's control id.
class FigureCheck {
  public:
    virtual ~FigureCheck() = default;
    [[nodiscard]] virtual bool has_figure(std::string_view id) const = 0;
};

// `page` as a help page model. The first level-one heading is the book's
// title; a figure becomes an image named by its control id and a caption,
// and is left out when `figures` has no image for it (null keeps every
// figure); a link "type/Button#text" is a topic link to "type/Button",
// fragment "text".
[[nodiscard]] gui_forms::HelpPageModel help_page_of(const Page& page, const FigureCheck* figures);

// The link target Pocket Reference navigates to: the page id, then
// "#fragment" when there is one.
[[nodiscard]] std::string link_target(std::string_view target, std::string_view fragment);

// The figures of `book`, loaded into an image list the first time a page
// shows one, at densities 1 and 2.
class FigureImages final : public FigureCheck {
  public:
    // Borrows `book`, which outlives the figures' use of it.
    FigureImages(const Book& book, std::shared_ptr<gui_forms::ImageList> images);
    [[nodiscard]] bool has_figure(std::string_view id) const override;
    // The images `page` shows, resolved for `scale` (the window's), for
    // HelpBook::set_images.
    [[nodiscard]] std::vector<gui_forms::HelpBookImage> images_of(const Page& page, double scale) const;

  private:
    [[nodiscard]] bool load(std::string_view id) const;
    const Book& book_;
    std::shared_ptr<gui_forms::ImageList> images_;
};

} // namespace pocket_reference
