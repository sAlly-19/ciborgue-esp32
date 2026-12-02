import { useMemo } from 'react';
import { useWindowDimensions } from 'react-native';
import { columnsForWidth, computeLayoutMetrics, type LayoutMetrics } from '../constants/layout';

export interface ResponsiveState extends LayoutMetrics {
  columnsFor: (minCell: number, maxColumns?: number) => number;
}

export function useResponsive(): ResponsiveState {
  const { width, height, fontScale } = useWindowDimensions();

  return useMemo(() => {
    const metrics = computeLayoutMetrics({ width, height, fontScale });
    const availableWidth = Math.max(240, metrics.width - metrics.navWidth - metrics.horizontalPadding * 2);
    return {
      ...metrics,
      columnsFor: (minCell: number, maxColumns = 4) =>
        columnsForWidth(availableWidth, minCell, maxColumns, metrics.gap, metrics.fontScale),
    };
  }, [fontScale, height, width]);
}
