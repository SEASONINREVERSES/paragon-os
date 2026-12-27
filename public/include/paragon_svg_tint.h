/*
 * Paragon OS — M70 MIT .svg/.svgz Loader, CSS current-color-scheme Tinting
 * & FAT32 Symlink Alias Resolver
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 */

#ifndef PARAGON_SVG_TINT_H
#define PARAGON_SVG_TINT_H

#include "paragon_colors.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#include <string>
#include <unordered_map>
#include <vector>

namespace paragon {

static constexpr size_t kMaxSvgInflatedBytes = 4U * 1024U * 1024U;

/* Returns true if raw bytes begin with gzip magic (0x1f 0x8b). */
bool isSvgzBuffer(const uint8_t *data, size_t len);

/*
 * Inflate a gzip (.svgz) buffer into UTF-8 SVG bytes using zlib.
 * Rejects corrupt streams or outputs exceeding max_out_bytes (bomb guard).
 */
bool inflateSvgzBuffer(const uint8_t *data,
                       size_t len,
                       std::string &out_svg,
                       size_t max_out_bytes = kMaxSvgInflatedBytes);

/*
 * Build the <style id="current-color-scheme" type="text/css">...</style>
 * block populated from the active PARAGON_COLOR_SCHEME.
 */
std::string buildCurrentColorSchemeCss(const PARAGON_COLOR_SCHEME &scheme);

/*
 * Inject or replace <style id="current-color-scheme"> in raw SVG XML.
 * Works on both plain .svg and gzip-compressed .svgz input buffers.
 */
bool tintSvgBytes(const uint8_t *raw_data,
                  size_t raw_len,
                  const PARAGON_COLOR_SCHEME &scheme,
                  std::string &out_tinted_svg);

/*
 * Parse a FAT32-flattened aliases.map file ("alias_rel_path\ttarget_rel_path\n")
 * and resolve an icon relative path (handling chained aliases with cycle guard).
 */
struct IconAliasTable {
    std::unordered_map<std::string, std::string> aliases;

    bool parse(const std::string &map_text);
    std::string resolve(const std::string &rel_path, int max_hops = 8) const;
};

} /* namespace paragon */

#ifdef QT_SVG_LIB
#include <QByteArray>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QSvgRenderer>
#include <QFile>

namespace paragon {

inline QPixmap renderTintedSvgToPixmap(const uint8_t *raw_data,
                                       size_t raw_len,
                                       const PARAGON_COLOR_SCHEME &scheme,
                                       int width,
                                       int height) {
    std::string tinted;
    if (!tintSvgBytes(raw_data, raw_len, scheme, tinted) || width <= 0 || height <= 0) {
        return QPixmap();
    }
    QSvgRenderer renderer(QByteArray(tinted.data(), static_cast<int>(tinted.size())));
    if (!renderer.isValid()) {
        return QPixmap();
    }
    QPixmap pm(width, height);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    renderer.render(&p);
    p.end();
    return pm;
}

inline QIcon loadTintedSvgIconFile(const QString &path,
                                   const PARAGON_COLOR_SCHEME &scheme,
                                   int size = 32) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return QIcon();
    }
    QByteArray raw = f.readAll();
    if (raw.isEmpty()) {
        return QIcon();
    }
    QPixmap pm = renderTintedSvgToPixmap(
        reinterpret_cast<const uint8_t *>(raw.constData()),
        static_cast<size_t>(raw.size()),
        scheme,
        size,
        size);
    return pm.isNull() ? QIcon() : QIcon(pm);
}

} /* namespace paragon */
#endif /* QT_SVG_LIB */
#endif /* __cplusplus */

#endif /* PARAGON_SVG_TINT_H */
