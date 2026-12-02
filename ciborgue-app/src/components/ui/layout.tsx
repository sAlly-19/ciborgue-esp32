import { Children, isValidElement, type ComponentProps, type ReactNode, useState } from 'react';
import { StyleSheet, View, type StyleProp, type ViewStyle, useWindowDimensions } from 'react-native';
import { columnsForWidth } from '../../constants/layout';
import { useResponsive } from '../../hooks/use-responsive';
import { usePalette } from '../theme';
import { Txt } from './typography';

function isHiddenElement(child: ReactNode): boolean {
  if (!isValidElement<{ style?: StyleProp<ViewStyle> }>(child) || !child.props.style) return false;
  return StyleSheet.flatten(child.props.style)?.display === 'none';
}

export function Row({ children, gap, style }: { children: ReactNode; gap?: number; style?: StyleProp<ViewStyle> }) {
  return <View style={[styles.row, gap !== undefined ? { gap } : undefined, style]}>{children}</View>;
}

export function Grid({
  children,
  minCell = 280,
  maxColumns = 2,
  gap = 12,
  role,
}: {
  children: ReactNode;
  minCell?: number;
  maxColumns?: number;
  gap?: number;
  role?: ComponentProps<typeof View>['accessibilityRole'];
}) {
  const [width, setWidth] = useState(0);
  const { fontScale } = useWindowDimensions();
  const count = columnsForWidth(width, minCell, maxColumns, gap, fontScale);
  const items = Children.toArray(children);
  const visibleItems: ReactNode[] = [];
  const hiddenItems: ReactNode[] = [];

  for (const child of items) {
    if (isHiddenElement(child)) hiddenItems.push(child);
    else visibleItems.push(child);
  }

  const rows: ReactNode[][] = [];
  if (count > 1) {
    for (let i = 0; i < visibleItems.length; i += count) {
      rows.push(visibleItems.slice(i, i + count));
    }
  }

  return (
    <View
      accessibilityRole={role}
      style={[styles.gridContainer, { gap }]}
      onLayout={event => setWidth(event.nativeEvent.layout.width)}>
      {count === 1
        ? visibleItems.map((child, idx) => (
            <View key={idx} style={styles.singleCell}>
              {child}
            </View>
          ))
        : rows.map((row, rowIndex) => {
            const missing = count - row.length;
            return (
              <View key={rowIndex} style={[styles.gridRow, { gap }]}>
                {row.map((child, cellIndex) => (
                  <View key={cellIndex} style={styles.gridCell}>
                    {child}
                  </View>
                ))}
                {missing > 0 &&
                  Array.from({ length: missing }, (_, spacerIndex) => (
                    <View key={`spacer-${spacerIndex}`} style={styles.gridCell} pointerEvents="none" />
                  ))}
              </View>
            );
          })}
      {hiddenItems.length > 0 && <View style={styles.hiddenContainer}>{hiddenItems}</View>}
    </View>
  );
}

export function BalancedColumns({
  columns,
  gap,
  children,
}: {
  columns: number;
  gap?: number;
  children: ReactNode;
}) {
  const responsive = useResponsive();
  const resolvedGap = gap ?? responsive.gap;
  const items = Children.toArray(children);
  const colCount = Math.max(1, Math.floor(columns));

  if (colCount === 1) {
    return <View style={{ gap: resolvedGap }}>{items}</View>;
  }

  const lanes: ReactNode[][] = Array.from({ length: colCount }, () => []);
  items.forEach((child, index) => {
    lanes[index % colCount].push(child);
  });

  return (
    <View style={[styles.columnsRow, { gap: resolvedGap }]}>
      {lanes.map((lane, laneIndex) => {
        const allHidden = lane.length > 0 && lane.every(isHiddenElement);
        return (
          <View
            key={laneIndex}
            style={[styles.columnLane, { gap: resolvedGap, display: allHidden ? 'none' : undefined }]}>
            {lane}
          </View>
        );
      })}
    </View>
  );
}

export function Card({
  title,
  children,
  style,
}: {
  title: string;
  children: ReactNode;
  style?: ComponentProps<typeof View>['style'];
}) {
  const c = usePalette();
  const { cardPadding } = useResponsive();
  return (
    <View
      style={[
        styles.card,
        { backgroundColor: c.surface, borderColor: c.line, padding: cardPadding },
        style,
      ]}>
      <Txt style={styles.cardTitle}>{title}</Txt>
      {children}
    </View>
  );
}

const styles = StyleSheet.create({
  row: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 8 },
  gridContainer: { width: '100%' },
  gridRow: { flexDirection: 'row', alignItems: 'stretch', width: '100%' },
  gridCell: { flex: 1, minWidth: 0 },
  singleCell: { width: '100%' },
  hiddenContainer: { display: 'none' },
  columnsRow: { flexDirection: 'row', alignItems: 'flex-start' },
  columnLane: { flex: 1, minWidth: 0 },
  card: { borderRadius: 16, borderWidth: StyleSheet.hairlineWidth, gap: 12 },
  cardTitle: { fontSize: 18, lineHeight: 24, fontWeight: '800' },
});
