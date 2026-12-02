export const BREAKPOINTS = {
  extraNarrowMax: 359,
  compactMax: 599,
  mediumMax: 839,
  wideExpandedMin: 1120,
  shortHeightMax: 499,
} as const;

export const TOUCH_TARGET = 48;

export const NAV_DIMENSIONS = {
  railWidth: 80,
  railCompactWidth: 68,
  sidebarWidth: 236,
  dockMaxWidth: 380,
} as const;

export const CONTENT_MAX_WIDTH = {
  compact: 640,
  medium: 880,
  expanded: 1160,
} as const;

export const CHAT_MAX_WIDTH = 760;
export const CHAT_BUBBLE_MAX_WIDTH = 520;

export type SizeClass = 'compact' | 'medium' | 'expanded';
export type NavMode = 'dock' | 'rail' | 'sidebar';
export type SheetMode = 'bottom' | 'side' | 'dialog' | 'compact-dialog';

export interface LayoutMetrics {
  width: number;
  height: number;
  fontScale: number;
  sizeClass: SizeClass;
  navMode: NavMode;
  isExtraNarrow: boolean;
  isCompact: boolean;
  isMedium: boolean;
  isExpanded: boolean;
  isWideExpanded: boolean;
  isLandscape: boolean;
  isShortHeight: boolean;
  isLargeFont: boolean;
  horizontalPadding: number;
  cardPadding: number;
  gap: number;
  contentMaxWidth: number;
  useSplitView: boolean;
  navWidth: number;
}

export function computeLayoutMetrics({
  width,
  height,
  fontScale = 1,
}: {
  width: number;
  height: number;
  fontScale?: number;
}): LayoutMetrics {
  const safeWidth = Math.max(0, width);
  const safeHeight = Math.max(0, height);
  const safeScale = Math.max(0.5, fontScale || 1);

  const isLandscape = safeWidth > safeHeight;
  const isShortHeight = safeHeight <= BREAKPOINTS.shortHeightMax && isLandscape;
  const sizeClass: SizeClass =
    safeWidth >= BREAKPOINTS.mediumMax + 1
      ? 'expanded'
      : safeWidth >= BREAKPOINTS.compactMax + 1
        ? 'medium'
        : 'compact';

  const isCompact = sizeClass === 'compact';
  const isMedium = sizeClass === 'medium';
  const isExpanded = sizeClass === 'expanded';
  const isExtraNarrow = safeWidth <= BREAKPOINTS.extraNarrowMax;
  const isWideExpanded = safeWidth >= BREAKPOINTS.wideExpandedMin && !isShortHeight;
  const isLargeFont = safeScale >= 1.3;

  const navMode: NavMode =
    isExpanded && !isShortHeight
      ? 'sidebar'
      : isMedium || isShortHeight
        ? 'rail'
        : 'dock';

  const navWidth =
    navMode === 'sidebar'
      ? NAV_DIMENSIONS.sidebarWidth
      : navMode === 'rail'
        ? isShortHeight
          ? NAV_DIMENSIONS.railCompactWidth
          : NAV_DIMENSIONS.railWidth
        : 0;

  const useSplitView = isExpanded && !isShortHeight && safeScale < 1.6;
  const horizontalPadding = isExtraNarrow ? 12 : isCompact ? 18 : isMedium ? 24 : 28;
  const cardPadding = isExtraNarrow ? 14 : isCompact ? 17 : 20;
  const gap = isExtraNarrow ? 10 : isCompact ? 12 : 16;

  return {
    width: safeWidth,
    height: safeHeight,
    fontScale: safeScale,
    sizeClass,
    navMode,
    isExtraNarrow,
    isCompact,
    isMedium,
    isExpanded,
    isWideExpanded,
    isLandscape,
    isShortHeight,
    isLargeFont,
    horizontalPadding,
    cardPadding,
    gap,
    contentMaxWidth: CONTENT_MAX_WIDTH[sizeClass],
    useSplitView,
    navWidth,
  };
}

export function resolveSheetMode(
  metrics: LayoutMetrics,
  presentation: 'auto' | 'sheet' | 'dialog' = 'auto',
): SheetMode {
  if (metrics.isShortHeight) return 'compact-dialog';
  if (metrics.isCompact) return 'bottom';
  if (presentation === 'dialog') return 'dialog';
  return 'side';
}

export function columnsForWidth(
  availableWidth: number,
  minCell: number,
  maxColumns: number,
  gap = 12,
  fontScale = 1,
): number {
  const scaledMinCell = minCell * Math.max(1, fontScale);
  return Math.min(maxColumns, Math.max(1, Math.floor((availableWidth + gap) / (scaledMinCell + gap))));
}
