#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <climits>
#include <optional>
#include <vector>

namespace dbl::win {

enum class SnapEdge { Left, Right, Top, Bottom };

struct SnapTarget {
    RECT bounds{};
    HWND hwnd = nullptr;
};

struct SnapMatch {
    SnapEdge sourceEdge = SnapEdge::Left;
    SnapEdge targetEdge = SnapEdge::Left;
    int coordinate = 0;
    int resolvedOrigin = 0;
    HWND targetHwnd = nullptr; // nullptr => monitor work area edge
    bool usesSpacing = false;
    int delta = 0;
};

struct MoveSnapResult {
    RECT bounds{};
    std::optional<SnapMatch> horizontal;
    std::optional<SnapMatch> vertical;
};

// Pure physical-pixel magnetic snap solver for moving windows.
// Snaps against other boxes (flush alignment priority 2, spaced docking priority 1)
// and monitor work area edges (inset margin, priority 0) with sticky hysteresis.
MoveSnapResult ResolveMove(
    const RECT& proposed,
    const std::vector<SnapTarget>& targets,
    const RECT* workArea,
    int spacingPx,
    int engageThresholdPx,
    int releaseThresholdPx,
    const std::optional<SnapMatch>& stickyH = std::nullopt,
    const std::optional<SnapMatch>& stickyV = std::nullopt);

// Pure physical-pixel magnetic snap solver for resizing a single edge.
// Rejects matches that would yield a dimension outside [minSizePx, maxSizePx].
std::optional<SnapMatch> ResolveResizeEdge(
    const RECT& proposed,
    SnapEdge sourceEdge,
    const std::vector<SnapTarget>& targets,
    const RECT* workArea,
    int spacingPx,
    int thresholdPx,
    int minSizePx = 1,
    int maxSizePx = INT_MAX);

} // namespace dbl::win
