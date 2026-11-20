#pragma once
// Themed icon access for the Lucide SVG set embedded under :/icons (see src/app/resources.qrc).
//
//   button->setIcon(Icons::get("play"));                 // follows the theme, crisp at any size / DPR
//   label->setPixmap(Icons::pixmap("info", 16, Theme::tok().info));
//
// Names are Lucide names (https://lucide.dev). A few legacy/alias names are mapped to the current
// canonical files (e.g. "more-horizontal" -> "ellipsis", "alert-triangle" -> "triangle-exclamation-point");
// see kAliases in Icons.cpp. Unknown names yield a null icon and a one-time warning.
//
// QIcon objects returned by get() render lazily through a QIconEngine, so they re-tint automatically when the
// theme changes (the engine reads Theme tokens at paint time; the pixmap cache is cleared on Theme::changed).
// Mode/state colours: Normal = role colour, Active = fg, Disabled = fgDim, Selected or On(checked) = accentFg
// (except for roles with a fixed meaning: Accent/OnAccent/status/OnVideo keep their colour when on).
#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>
#include <QStringList>

namespace Icons {

enum class Role {
    Normal,   // fg
    Muted,    // fgMuted (secondary chrome icons)
    Accent,   // accentFg
    OnAccent, // onAccent (icons on accent-filled buttons)
    Ok, Warn, Err, Info,
    OnVideo,  // near-white, for overlays on the video well (same in both themes)
};

// Themed, state-aware icon.
QIcon get(const QString& name, Role role = Role::Normal);
// One-off pixmap at `px` logical pixels in an explicit colour (device pixel ratio = the primary screen's
// unless dpr > 0).
QPixmap pixmap(const QString& name, int px, const QColor& color, qreal dpr = 0);
// Colour for a role in the current theme.
QColor roleColor(Role role);
// Canonical file name for a (possibly aliased) icon name; empty if the icon does not exist.
QString resolve(const QString& name);
// All embedded icon names (canonical).
QStringList available();
// Drop all cached renders (called automatically on Theme::changed()).
void clearCache();

} // namespace Icons
