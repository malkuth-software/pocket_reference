// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "reference_help.hpp"

#include <gui_forms/help/helpbook_section/helpbook_section.hpp>

#include <stxlib/optional.hpp>
#include <cstddef>
#include <span>
#include <utility>

namespace gf = gui_forms;

namespace pocket_reference {
namespace {

// Appends `runs` to the model's runs and returns the index of the first.
std::size_t append_runs(const std::vector<Run>& runs, gf::HelpPageModel& model) {
    const std::size_t first = model.runs.size();
    for (const Run& run : runs) {
        gf::HelpPageRun converted{};
        converted.text = run.text;
        converted.code = run.code;
        converted.bold = run.bold;
        converted.italic = run.italic;
        if (run.link != no_link) converted.link = stxlib::Optional<std::size_t>::of(run.link);
        model.runs.push_back(std::move(converted));
    }
    return first;
}

// A block of `kind` over `runs`, held by `depth` signatures.
gf::HelpPageBlock block_over(gf::HelpPageBlockKind kind, const std::vector<Run>& runs, std::size_t depth,
                             gf::HelpPageModel& model) {
    gf::HelpPageBlock block{};
    block.kind = kind;
    block.indent = depth;
    block.first_run = append_runs(runs, model);
    block.run_count = runs.size();
    return block;
}

// A block of `kind` over one run of code text.
gf::HelpPageBlock code_block(gf::HelpPageBlockKind kind, std::string text, std::size_t depth,
                             gf::HelpPageModel& model) {
    gf::HelpPageBlock block{};
    block.kind = kind;
    block.indent = depth;
    block.language = gf::HelpCodeLanguage::cpp;
    block.first_run = model.runs.size();
    block.run_count = 1U;
    gf::HelpPageRun run{};
    run.text = std::move(text);
    run.code = true;
    model.runs.push_back(std::move(run));
    return block;
}

// Appends each of `cells` as a cell of `block`.
void append_cells(const std::vector<std::vector<Run>>& cells, gf::HelpPageBlock& block, gf::HelpPageModel& model) {
    block.first_cell = model.cells.size();
    block.cell_count = cells.size();
    for (const std::vector<Run>& cell : cells) {
        gf::HelpPageCell converted{};
        converted.first_run = append_runs(cell, model);
        converted.run_count = cell.size();
        model.cells.push_back(converted);
    }
}

} // namespace

std::string link_target(std::string_view target, std::string_view fragment) {
    std::string result(target);
    if (!fragment.empty()) {
        result += '#';
        result += fragment;
    }
    return result;
}

gf::HelpPageModel help_page_of(const Page& page, const FigureCheck* figures) {
    gf::HelpPageModel model{};
    model.stable_id = page.id;
    model.title = page.title;
    for (const std::string& target : page.links) {
        gf::HelpPageLink link{};
        link.kind = gf::HelpLinkKind::topic;
        const std::size_t hash = target.find('#');
        link.target = target.substr(0U, hash);
        if (hash != std::string::npos) link.fragment = target.substr(hash + 1U);
        model.links.push_back(std::move(link));
    }
    bool titled = false;
    for (const Block& block : page.blocks) {
        switch (block.kind) {
        case BlockKind::heading1:
            // The book draws the title over its rule; a later level-one
            // heading is a heading of the page.
            if (!titled) {
                titled = true;
                model.title = runs_text(block.runs);
                break;
            }
            [[fallthrough]];
        case BlockKind::heading2:
        case BlockKind::heading3: {
            gf::HelpPageBlock heading = block_over(gf::HelpPageBlockKind::heading, block.runs, block.depth, model);
            heading.level = block.kind == BlockKind::heading3 ? 3U : 1U;
            heading.anchor = block.anchor;
            model.blocks.push_back(std::move(heading));
            break;
        }
        case BlockKind::paragraph:
            model.blocks.push_back(block_over(gf::HelpPageBlockKind::paragraph, block.runs, block.depth, model));
            break;
        case BlockKind::signature: {
            gf::HelpPageBlock signature = code_block(gf::HelpPageBlockKind::signature,
                                                     block.lines.empty() ? std::string{} : block.lines[0],
                                                     block.depth, model);
            signature.anchor = block.anchor;
            model.blocks.push_back(std::move(signature));
            break;
        }
        case BlockKind::term: {
            gf::HelpPageBlock term = block_over(gf::HelpPageBlockKind::term, block.runs, block.depth, model);
            term.anchor = block.anchor;
            model.blocks.push_back(std::move(term));
            break;
        }
        case BlockKind::definition:
            model.blocks.push_back(block_over(gf::HelpPageBlockKind::definition, block.runs, block.depth, model));
            break;
        case BlockKind::code: {
            std::string text;
            for (const std::string& line : block.lines) {
                if (!text.empty()) text += '\n';
                text += line;
            }
            model.blocks.push_back(code_block(gf::HelpPageBlockKind::code, std::move(text), block.depth, model));
            break;
        }
        case BlockKind::table_header:
        case BlockKind::table_row: {
            gf::HelpPageBlock row{};
            row.kind = gf::HelpPageBlockKind::table_row;
            row.indent = block.depth;
            row.header = block.kind == BlockKind::table_header;
            row.first_run = model.runs.size();
            append_cells(block.cells, row, model);
            model.blocks.push_back(std::move(row));
            break;
        }
        case BlockKind::figure: {
            // No specimen of this control: no figure, and no space for one.
            if (figures != nullptr && !(*figures).has_figure(block.target)) break;
            gf::HelpPageImage image{};
            image.source = block.target;
            image.alternative = runs_text(block.runs);
            model.images.push_back(std::move(image));
            gf::HelpPageBlock shown{};
            shown.kind = gf::HelpPageBlockKind::image;
            shown.indent = block.depth;
            shown.image = stxlib::Optional<std::size_t>::of(model.images.size() - 1U);
            shown.first_run = model.runs.size();
            model.blocks.push_back(std::move(shown));
            if (!block.runs.empty()) {
                model.blocks.push_back(block_over(gf::HelpPageBlockKind::caption, block.runs, block.depth, model));
            }
            break;
        }
        case BlockKind::card: {
            gf::HelpPageBlock card = block_over(gf::HelpPageBlockKind::card, block.runs, block.depth, model);
            append_cells(block.cells, card, model);
            model.blocks.push_back(std::move(card));
            break;
        }
        }
    }
    return model;
}

FigureImages::FigureImages(const Book& book, std::shared_ptr<gf::ImageList> images)
    : book_(book), images_(std::move(images)) {}

bool FigureImages::load(std::string_view id) const {
    if (images_ == nullptr || id.empty()) return false;
    gf::ImageList& images = *images_;
    if (images.contains_key(id)) return true;
    for (const FigureImage& figure : book_.figures()) {
        if (figure.id != id) continue;
        const std::span<const std::byte> png(reinterpret_cast<const std::byte*>(figure.png.data()), figure.png.size());
        if (!images.contains_key(id)) {
            static_cast<void>(images.add_png(std::string(id), png, static_cast<double>(figure.density)));
        } else {
            static_cast<void>(images.set_variant_png(std::string(id), gf::ImageVisualState::normal,
                                                     static_cast<double>(figure.density), png));
        }
    }
    return images.contains_key(id);
}

bool FigureImages::has_figure(std::string_view id) const {
    return load(id);
}

std::vector<gf::HelpBookImage> FigureImages::images_of(const Page& page, double scale) const {
    std::vector<gf::HelpBookImage> result;
    for (const Block& block : page.blocks) {
        if (block.kind != BlockKind::figure || !load(block.target)) continue;
        const gf::ImageListResolution resolved =
            (*images_).resolve(std::string_view(block.target), gf::ImageVisualState::normal, scale);
        if (!resolved || resolved.resolved_scale <= 0.0) continue;
        gf::HelpBookImage image{};
        image.name = block.target;
        image.image = resolved.image;
        image.size = gf::Size{resolved.source_size.width / resolved.resolved_scale,
                              resolved.source_size.height / resolved.resolved_scale};
        result.push_back(std::move(image));
    }
    return result;
}

} // namespace pocket_reference
