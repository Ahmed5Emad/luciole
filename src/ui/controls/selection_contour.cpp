#include "ui/controls/selection_contour.h"

#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "render/scene/image_node.h"
#include "ui/style.h"

#include <algorithm>
#include <cairo.h>
#include <cmath>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

namespace {
  void contour(
      cairo_t* cr, const std::vector<std::uint8_t>& selected, std::size_t columns, double columnStride,
      double rowStride, double width, double height, double radius, double inset
  ) {
    const auto rows = selected.size() / columns;
    const double gridX = -(columnStride * static_cast<double>(columns) - width) * 0.5;
    const double gridY = -(rowStride * static_cast<double>(rows) - height) * 0.5;
    for (std::size_t y = 0; y < rows; ++y) {
      for (std::size_t x = 0; x < columns; ++x) {
        if (selected[y * columns + x] == 0) {
          continue;
        }
        const double left = std::clamp(gridX + static_cast<double>(x) * columnStride + inset, 1.0, width - 1.0);
        const double top = std::clamp(gridY + static_cast<double>(y) * rowStride + inset, 1.0, height - 1.0);
        const double right =
            std::clamp(gridX + (static_cast<double>(x) + 1.0) * columnStride - inset, 1.0, width - 1.0);
        const double bottom = std::clamp(gridY + (static_cast<double>(y) + 1.0) * rowStride - inset, 1.0, height - 1.0);
        if (right <= left || bottom <= top) {
          continue;
        }
        const double r = std::min({radius, (right - left) * 0.5, (bottom - top) * 0.5});
        if (r <= 0) {
          cairo_rectangle(cr, left, top, right - left, bottom - top);
          continue;
        }
        constexpr double quarter = std::numbers::pi * 0.5;
        cairo_move_to(cr, left + r, top);
        cairo_line_to(cr, right - r, top);
        cairo_arc(cr, right - r, top + r, r, -quarter, 0);
        cairo_line_to(cr, right, bottom - r);
        cairo_arc(cr, right - r, bottom - r, r, 0, quarter);
        cairo_line_to(cr, left + r, bottom);
        cairo_arc(cr, left + r, bottom - r, r, quarter, std::numbers::pi);
        cairo_line_to(cr, left, top + r);
        cairo_arc(cr, left + r, top + r, r, std::numbers::pi, std::numbers::pi + quarter);
        cairo_close_path(cr);
      }
    }
  }
  using Surface = std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)>;
  using Context = std::unique_ptr<cairo_t, decltype(&cairo_destroy)>;
} // namespace

float SelectionContour::cornerRadius() { return Style::scaledRadius(kBaseCornerRadius); }

SelectionContour::SelectionContour() : m_radius(cornerRadius()) {
  setHitTestVisible(false);
  m_fill = static_cast<ImageNode*>(addChild(std::make_unique<ImageNode>()));
  m_outline = static_cast<ImageNode*>(addChild(std::make_unique<ImageNode>()));
  m_fill->setAlphaMaskTint(true);
  m_fill->setMonochromeTint(true);
  m_outline->setAlphaMaskTint(true);
  m_outline->setMonochromeTint(true);
  m_paletteConn = paletteChanged().connect([this] { markLayoutDirty(); });
  m_radiusConn = Style::cornerRadiusChanged().connect([this] {
    m_radius = cornerRadius();
    m_dirty = true;
    markLayoutDirty();
  });
}
SelectionContour::~SelectionContour() { releaseTextures(); }
void SelectionContour::releaseTextures() {
  if (m_textures != nullptr) {
    if (m_fillTexture.valid()) {
      m_textures->unload(m_fillTexture);
    }
    if (m_outlineTexture.valid()) {
      m_textures->unload(m_outlineTexture);
    }
  }
}
void SelectionContour::bind(
    std::vector<std::uint8_t> selected, std::size_t columns, float columnStride, float rowStride
) {
  if (selected != m_selected || columns != m_columns || columnStride != m_columnStride || rowStride != m_rowStride) {
    m_selected = std::move(selected);
    m_columns = columns;
    m_columnStride = columnStride;
    m_rowStride = rowStride;
    m_dirty = true;
    markLayoutDirty();
  }
}
void SelectionContour::doLayout(Renderer& renderer) {
  // A calm tinted block per selected cell; the outline matches the fill.
  m_fill->setTint(resolveColorSpec(colorSpecFromRole(ColorRole::PrimaryContainer)));
  m_outline->setTint(resolveColorSpec(colorSpecFromRole(ColorRole::PrimaryContainer)));
  if (!visible()) {
    return;
  }
  if (width() <= 2 || height() <= 2 || m_columns == 0) {
    return;
  }
  // Keep mask memory bounded even on unusually large or highly scaled surfaces.
  const float scale = std::min(renderer.renderScale(), 4096.0F / std::max(width(), height()));
  if (m_dirty || width() != m_rasterWidth || height() != m_rasterHeight || scale != m_rasterScale) {
    m_textures = &renderer.textureManager();
    const int pixelWidth = (static_cast<int>(std::ceil(width() * scale)) + 3) & ~3;
    const int pixelHeight = static_cast<int>(std::ceil(height() * scale));
    Surface fill(cairo_image_surface_create(CAIRO_FORMAT_A8, pixelWidth, pixelHeight), &cairo_surface_destroy);
    Surface outline(cairo_image_surface_create(CAIRO_FORMAT_A8, pixelWidth, pixelHeight), &cairo_surface_destroy);
    Context fillContext(cairo_create(fill.get()), &cairo_destroy);
    Context outlineContext(cairo_create(outline.get()), &cairo_destroy);
    cairo_scale(fillContext.get(), scale, scale);
    cairo_set_source_rgba(fillContext.get(), 1, 1, 1, 1);
    contour(
        fillContext.get(), m_selected, m_columns, m_columnStride, m_rowStride, width(), height(), m_radius, kCellInset
    );
    const std::unique_ptr<cairo_path_t, decltype(&cairo_path_destroy)> path(
        cairo_copy_path(fillContext.get()), &cairo_path_destroy
    );
    cairo_fill(fillContext.get());
    cairo_scale(outlineContext.get(), scale, scale);
    cairo_set_source_rgba(outlineContext.get(), 1, 1, 1, 1);
    cairo_append_path(outlineContext.get(), path.get());
    cairo_set_line_width(outlineContext.get(), Style::focusRingWidth);
    cairo_stroke(outlineContext.get());
    cairo_surface_flush(fill.get());
    cairo_surface_flush(outline.get());
    releaseTextures();
    m_fillTexture = m_textures->loadFromPixels(
        cairo_image_surface_get_data(fill.get()), pixelWidth, pixelHeight, TextureDataFormat::Alpha
    );
    m_outlineTexture = m_textures->loadFromPixels(
        cairo_image_surface_get_data(outline.get()), pixelWidth, pixelHeight, TextureDataFormat::Alpha
    );
    m_fill->setTextureId(m_fillTexture.id);
    m_outline->setTextureId(m_outlineTexture.id);
    m_fill->setTextureSize(pixelWidth, pixelHeight);
    m_outline->setTextureSize(pixelWidth, pixelHeight);
    m_rasterWidth = width();
    m_rasterHeight = height();
    m_rasterScale = scale;
    m_dirty = false;
  }
  const float imageWidth = std::ceil(width() * scale / 4) * 4 / scale;
  const float imageHeight = std::ceil(height() * scale) / scale;
  m_fill->arrange(renderer, {0, 0, imageWidth, imageHeight});
  m_outline->arrange(renderer, {0, 0, imageWidth, imageHeight});
}
void SelectionContour::doInvalidateGpuResources(Renderer&) {
  m_fillTexture = {};
  m_outlineTexture = {};
  m_fill->setTextureId({});
  m_outline->setTextureId({});
  m_dirty = true;
  markLayoutDirty();
}
