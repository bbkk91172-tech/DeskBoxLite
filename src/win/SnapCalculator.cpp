#include "win/SnapCalculator.h"

#include <algorithm>
#include <cstdlib>

namespace dbl::win {

namespace {

struct SnapCandidate {
    SnapMatch match{};
    int priority = 0;
    int perpendicularGap = 0;
    int perpendicularCenterDistance = 0;
};

int RectWidth(const RECT& r) {
    return r.right - r.left;
}

int RectHeight(const RECT& r) {
    return r.bottom - r.top;
}

bool IsHorizontalEdge(SnapEdge edge) {
    return edge == SnapEdge::Left || edge == SnapEdge::Right;
}

int GetEdgeCoordinate(const RECT& bounds, SnapEdge edge) {
    switch (edge) {
        case SnapEdge::Left: return bounds.left;
        case SnapEdge::Right: return bounds.right;
        case SnapEdge::Top: return bounds.top;
        case SnapEdge::Bottom: return bounds.bottom;
    }
    return 0;
}

int IntervalGap(int firstStart, int firstEnd, int secondStart, int secondEnd) {
    if (firstEnd < secondStart) {
        return secondStart - firstEnd;
    }
    return secondEnd < firstStart ? firstStart - secondEnd : 0;
}

SnapCandidate CreateCandidate(
    const RECT& source,
    SnapEdge sourceEdge,
    SnapEdge targetEdge,
    int coordinate,
    HWND targetHwnd,
    bool usesSpacing,
    int priority,
    int perpendicularGap,
    int perpendicularCenterDistance,
    std::optional<int> distanceToTarget = std::nullopt) {
    int resolvedOrigin = 0;
    switch (sourceEdge) {
        case SnapEdge::Left: resolvedOrigin = coordinate; break;
        case SnapEdge::Right: resolvedOrigin = coordinate - RectWidth(source); break;
        case SnapEdge::Top: resolvedOrigin = coordinate; break;
        case SnapEdge::Bottom: resolvedOrigin = coordinate - RectHeight(source); break;
    }

    const int delta = distanceToTarget.has_value()
        ? *distanceToTarget
        : std::abs(GetEdgeCoordinate(source, sourceEdge) - coordinate);

    return SnapCandidate{
        SnapMatch{
            sourceEdge,
            targetEdge,
            coordinate,
            resolvedOrigin,
            targetHwnd,
            usesSpacing,
            delta,
        },
        priority,
        perpendicularGap,
        perpendicularCenterDistance,
    };
}

SnapCandidate CreateWorkAreaCandidate(
    const RECT& source,
    const RECT& workArea,
    SnapEdge sourceEdge,
    int inset) {
    const int boundary = GetEdgeCoordinate(workArea, sourceEdge);
    const int direction = (sourceEdge == SnapEdge::Left || sourceEdge == SnapEdge::Top) ? 1 : -1;
    const int coordinate = boundary + direction * inset;
    // The whole margin is a snap target. Dragging all the way to the physical
    // edge must not release the guide when the gap exceeds the snap threshold.
    const int distanceInside = (GetEdgeCoordinate(source, sourceEdge) - boundary) * direction;
    const int delta = std::max(-distanceInside, distanceInside - inset);
    return CreateCandidate(
        source,
        sourceEdge,
        sourceEdge,
        coordinate,
        nullptr,
        inset > 0,
        0,
        0,
        0,
        std::max(0, delta));
}

bool IsBetter(const SnapCandidate& candidate, const SnapCandidate& current) {
    if (candidate.match.delta != current.match.delta) {
        return candidate.match.delta < current.match.delta;
    }
    if (candidate.priority != current.priority) {
        return candidate.priority > current.priority;
    }
    if (candidate.perpendicularGap != current.perpendicularGap) {
        return candidate.perpendicularGap < current.perpendicularGap;
    }
    return candidate.perpendicularCenterDistance < current.perpendicularCenterDistance;
}

void ConsiderCandidate(
    const SnapCandidate& candidate,
    int threshold,
    std::optional<SnapCandidate>& best) {
    if (candidate.match.delta > threshold) {
        return;
    }
    if (best.has_value() && !IsBetter(candidate, *best)) {
        return;
    }
    best = candidate;
}

void EvaluateWidgetCandidates(
    const RECT& source,
    const SnapTarget& target,
    int spacing,
    SnapEdge sourceEdge,
    int threshold,
    std::optional<SnapCandidate>& best) {
    const RECT& other = target.bounds;
    const bool horizontal = IsHorizontalEdge(sourceEdge);
    const int perpendicularGap = horizontal
        ? IntervalGap(source.top, source.bottom, other.top, other.bottom)
        : IntervalGap(source.left, source.right, other.left, other.right);
    const int perpendicularCenterDistance = horizontal
        ? std::abs(source.top + RectHeight(source) / 2 - (other.top + RectHeight(other) / 2))
        : std::abs(source.left + RectWidth(source) / 2 - (other.left + RectWidth(other) / 2));

    switch (sourceEdge) {
        case SnapEdge::Left:
            ConsiderCandidate(
                CreateCandidate(source, sourceEdge, SnapEdge::Left, other.left,
                                target.hwnd, false, 2, perpendicularGap, perpendicularCenterDistance),
                threshold, best);
            ConsiderCandidate(
                CreateCandidate(source, sourceEdge, SnapEdge::Right, other.right + spacing,
                                target.hwnd, true, 1, perpendicularGap, perpendicularCenterDistance),
                threshold, best);
            break;

        case SnapEdge::Right:
            ConsiderCandidate(
                CreateCandidate(source, sourceEdge, SnapEdge::Right, other.right,
                                target.hwnd, false, 2, perpendicularGap, perpendicularCenterDistance),
                threshold, best);
            ConsiderCandidate(
                CreateCandidate(source, sourceEdge, SnapEdge::Left, other.left - spacing,
                                target.hwnd, true, 1, perpendicularGap, perpendicularCenterDistance),
                threshold, best);
            break;

        case SnapEdge::Top:
            ConsiderCandidate(
                CreateCandidate(source, sourceEdge, SnapEdge::Top, other.top,
                                target.hwnd, false, 2, perpendicularGap, perpendicularCenterDistance),
                threshold, best);
            ConsiderCandidate(
                CreateCandidate(source, sourceEdge, SnapEdge::Bottom, other.bottom + spacing,
                                target.hwnd, true, 1, perpendicularGap, perpendicularCenterDistance),
                threshold, best);
            break;

        case SnapEdge::Bottom:
            ConsiderCandidate(
                CreateCandidate(source, sourceEdge, SnapEdge::Bottom, other.bottom,
                                target.hwnd, false, 2, perpendicularGap, perpendicularCenterDistance),
                threshold, best);
            ConsiderCandidate(
                CreateCandidate(source, sourceEdge, SnapEdge::Top, other.top - spacing,
                                target.hwnd, true, 1, perpendicularGap, perpendicularCenterDistance),
                threshold, best);
            break;
    }
}

void EvaluateEdgeCandidates(
    const RECT& source,
    const std::vector<SnapTarget>& targets,
    const RECT* workArea,
    int spacing,
    int workAreaInset,
    SnapEdge sourceEdge,
    int threshold,
    std::optional<SnapCandidate>& best) {
    for (const auto& target : targets) {
        EvaluateWidgetCandidates(source, target, spacing, sourceEdge, threshold, best);
    }
    if (workArea != nullptr) {
        ConsiderCandidate(
            CreateWorkAreaCandidate(source, *workArea, sourceEdge, workAreaInset),
            threshold, best);
    }
}

std::optional<SnapMatch> ResolveStickyMoveMatch(
    const RECT& source,
    const RECT* workArea,
    int workAreaInset,
    int releaseThreshold,
    const std::optional<SnapMatch>& sticky,
    bool horizontal) {
    if (!sticky.has_value() || horizontal != IsHorizontalEdge(sticky->sourceEdge)) {
        return std::nullopt;
    }

    if (sticky->targetHwnd == nullptr) {
        if (workArea == nullptr) {
            return std::nullopt;
        }
        const SnapMatch current =
            CreateWorkAreaCandidate(source, *workArea, sticky->sourceEdge, workAreaInset).match;
        if (current.coordinate == sticky->coordinate && current.delta <= releaseThreshold) {
            return current;
        }
        return std::nullopt;
    }

    const int proposedOrigin = horizontal ? source.left : source.top;
    const int delta = std::abs(proposedOrigin - sticky->resolvedOrigin);
    if (delta <= releaseThreshold) {
        SnapMatch held = *sticky;
        held.delta = delta;
        return held;
    }
    return std::nullopt;
}

std::optional<SnapMatch> ResolveMoveAxis(
    const RECT& source,
    const std::vector<SnapTarget>& targets,
    const RECT* workArea,
    int spacing,
    int engageThreshold,
    int releaseThreshold,
    const std::optional<SnapMatch>& sticky,
    bool horizontal) {
    // Leave room on both sides when a widget nearly fills the work area.
    int inset = 0;
    if (workArea != nullptr) {
        const int slack = horizontal
            ? (RectWidth(*workArea) - RectWidth(source))
            : (RectHeight(*workArea) - RectHeight(source));
        inset = std::clamp(slack / 2, 0, spacing);
    }

    if (auto held = ResolveStickyMoveMatch(
            source, workArea, inset, releaseThreshold, sticky, horizontal)) {
        return held;
    }

    std::optional<SnapCandidate> best;
    EvaluateEdgeCandidates(
        source, targets, workArea, spacing, inset,
        horizontal ? SnapEdge::Left : SnapEdge::Top, engageThreshold, best);
    EvaluateEdgeCandidates(
        source, targets, workArea, spacing, inset,
        horizontal ? SnapEdge::Right : SnapEdge::Bottom, engageThreshold, best);
    if (best.has_value()) {
        return best->match;
    }
    return std::nullopt;
}

} // namespace

MoveSnapResult ResolveMove(
    const RECT& proposed,
    const std::vector<SnapTarget>& targets,
    const RECT* workArea,
    int spacingPx,
    int engageThresholdPx,
    int releaseThresholdPx,
    const std::optional<SnapMatch>& stickyH,
    const std::optional<SnapMatch>& stickyV) {
    const int spacing = std::max(0, spacingPx);
    const int engageThreshold = std::max(0, engageThresholdPx);
    const int releaseThreshold = std::max(engageThreshold, releaseThresholdPx);

    auto horizontal = ResolveMoveAxis(
        proposed, targets, workArea, spacing, engageThreshold, releaseThreshold, stickyH, true);
    auto vertical = ResolveMoveAxis(
        proposed, targets, workArea, spacing, engageThreshold, releaseThreshold, stickyV, false);

    const int width = RectWidth(proposed);
    const int height = RectHeight(proposed);
    const int left = horizontal.has_value() ? horizontal->resolvedOrigin : proposed.left;
    const int top = vertical.has_value() ? vertical->resolvedOrigin : proposed.top;

    return MoveSnapResult{
        RECT{left, top, left + width, top + height},
        horizontal,
        vertical,
    };
}

std::optional<SnapMatch> ResolveResizeEdge(
    const RECT& proposed,
    SnapEdge sourceEdge,
    const std::vector<SnapTarget>& targets,
    const RECT* workArea,
    int spacingPx,
    int thresholdPx,
    int minSizePx,
    int maxSizePx) {
    const int spacing = std::max(0, spacingPx);
    const int threshold = std::max(0, thresholdPx);

    std::optional<SnapCandidate> best;
    EvaluateEdgeCandidates(
        proposed, targets, workArea, spacing, spacing, sourceEdge, threshold, best);
    if (!best.has_value()) {
        return std::nullopt;
    }

    const SnapMatch& match = best->match;
    int size = 0;
    switch (sourceEdge) {
        case SnapEdge::Left: size = proposed.right - match.coordinate; break;
        case SnapEdge::Right: size = match.coordinate - proposed.left; break;
        case SnapEdge::Top: size = proposed.bottom - match.coordinate; break;
        case SnapEdge::Bottom: size = match.coordinate - proposed.top; break;
    }

    if (size >= minSizePx && size <= maxSizePx) {
        return match;
    }
    return std::nullopt;
}

} // namespace dbl::win
