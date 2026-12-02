import { Ionicons } from '@expo/vector-icons';
import * as Haptics from 'expo-haptics';
import { type ReactNode, useMemo, useState } from 'react';
import { PanResponder, Pressable, RefreshControl, ScrollView, StyleSheet, Text, View, type StyleProp, type ViewStyle } from 'react-native';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { TOUCH_TARGET } from '../../constants/layout';
import { useResponsive } from '../../hooks/use-responsive';
import { refresh, useConnectionValue } from '../../stores/robot';
import { usePalette } from '../theme';
import type { IconName } from './controls';
import { Notice } from './typography';

export type HeaderStatus = { label: string; tone: 'active' | 'idle' | 'error'; icon?: IconName };

function HeaderBadge({ status, onPress }: { status: HeaderStatus; onPress?: () => void }) {
  const c = usePalette();
  const { isExtraNarrow } = useResponsive();
  const tone = status.tone;
  const color = tone === 'active' ? c.accent : tone === 'error' ? c.danger : c.muted;
  const style = [
    styles.badge,
    {
      maxWidth: (isExtraNarrow ? '46%' : '43%') as `${number}%`,
      backgroundColor: tone === 'active' ? c.tint : tone === 'error' ? c.dangerTint : c.bg,
    },
  ];
  const content = (
    <>
      {status.icon ? (
        <Ionicons name={status.icon} size={15} color={color} />
      ) : (
        <View style={[styles.statusDot, { backgroundColor: color }]} />
      )}
      <Text numberOfLines={1} maxFontSizeMultiplier={1.3} style={[styles.badgeText, { color }]}>
        {status.label}
      </Text>
    </>
  );

  return onPress ? (
    <Pressable
      accessibilityRole="button"
      accessibilityLabel={`${status.label}. Abrir ajustes de conexão`}
      onPress={onPress}
      style={({ pressed }) => [...style, { opacity: pressed ? 0.65 : 1 }]}>
      {content}
    </Pressable>
  ) : (
    <View accessibilityLiveRegion="polite" style={style}>
      {content}
    </View>
  );
}

export function ConnectionLine({ onPress }: { onPress?: () => void }) {
  const online = useConnectionValue(data => data.online);
  const ready = useConnectionValue(data => data.ready);
  return (
    <HeaderBadge
      onPress={onPress}
      status={
        online
          ? { label: 'Online', tone: 'active' }
          : ready
            ? { label: 'Offline', tone: 'error' }
            : { label: 'Conectando', tone: 'idle' }
      }
    />
  );
}

function ConnectionProblem() {
  const error = useConnectionValue(data => data.error);
  return <Notice text={error} failed />;
}

export function Screen({
  title,
  icon,
  children,
  onRefresh,
  showConnection = true,
  status,
  onConnectionPress,
  onBack,
  backLabel = 'Voltar',
  scrollable = true,
  headerAction,
  maxWidth,
  contentStyle,
}: {
  title: string;
  icon?: IconName;
  children: ReactNode;
  onRefresh?: () => Promise<unknown>;
  showConnection?: boolean;
  status?: HeaderStatus;
  onConnectionPress?: () => void;
  onBack?: () => void;
  backLabel?: string;
  scrollable?: boolean;
  headerAction?: ReactNode;
  maxWidth?: number | 'full';
  contentStyle?: StyleProp<ViewStyle>;
}) {
  const c = usePalette();
  const insets = useSafeAreaInsets();
  const { horizontalPadding, contentMaxWidth, isExtraNarrow, isShortHeight, navMode, gap } = useResponsive();
  const [pulling, setPulling] = useState(false);

  const panResponder = useMemo(
    () =>
      onBack
        ? PanResponder.create({
            onMoveShouldSetPanResponder: (_, g) => {
              const startX = g.moveX !== undefined ? g.moveX - g.dx : g.x0;
              return startX <= 40 && g.dx > 25 && Math.abs(g.dy) < 30;
            },
            onPanResponderRelease: (_, g) => {
              if (g.dx > 60 && Math.abs(g.dy) < 50) {
                void Haptics.impactAsync?.(Haptics.ImpactFeedbackStyle.Light).catch(() => {});
                onBack();
              }
            },
          })
        : undefined,
    [onBack],
  );

  const leftInset = navMode === 'dock' ? insets.left : 0;
  const paddingHorizontal = {
    paddingLeft: Math.max(horizontalPadding, leftInset),
    paddingRight: Math.max(horizontalPadding, insets.right),
  };
  const resolvedMaxWidth = maxWidth === 'full' ? undefined : (maxWidth ?? contentMaxWidth);
  const bottomPadding = navMode === 'dock' ? insets.bottom + 88 : Math.max(24, insets.bottom + 16);
  const compactHeader = isExtraNarrow || isShortHeight;

  return (
    <View style={[styles.screen, { backgroundColor: c.bg }]} {...(panResponder?.panHandlers ?? {})}>
      <View style={[styles.header, { paddingTop: insets.top, backgroundColor: c.surface, borderBottomColor: c.line }]}>
        <View
          style={[
            styles.headerRow,
            resolvedMaxWidth ? { maxWidth: resolvedMaxWidth } : undefined,
            isShortHeight ? styles.headerRowCompact : undefined,
            paddingHorizontal,
          ]}>
          {onBack ? (
            <Pressable
              accessibilityRole="button"
              accessibilityLabel={backLabel}
              onPress={onBack}
              style={({ pressed }) => [styles.headerIcon, { backgroundColor: c.bg, opacity: pressed ? 0.65 : 1 }]}>
              <Ionicons name="arrow-back" size={23} color={c.text} />
            </Pressable>
          ) : (
            icon && (
              <View style={[styles.headerIcon, { backgroundColor: c.tint }]}>
                <Ionicons name={icon} size={22} color={c.accent} />
              </View>
            )
          )}
          <Text
            accessibilityRole="header"
            numberOfLines={1}
            ellipsizeMode="tail"
            style={[styles.title, compactHeader ? styles.titleCompact : undefined, { color: c.text }]}>
            {title}
          </Text>
          {headerAction}
          {showConnection ? (
            <ConnectionLine onPress={onConnectionPress} />
          ) : (
            status && <HeaderBadge status={status} />
          )}
        </View>
      </View>

      {scrollable ? (
        <ScrollView
          style={styles.screen}
          keyboardShouldPersistTaps="handled"
          contentContainerStyle={[
            styles.content,
            { gap, paddingBottom: bottomPadding },
            resolvedMaxWidth ? { maxWidth: resolvedMaxWidth } : undefined,
            paddingHorizontal,
            contentStyle,
          ]}
          refreshControl={
            showConnection || onRefresh ? (
              <RefreshControl
                refreshing={pulling}
                onRefresh={() => {
                  setPulling(true);
                  void Promise.allSettled([refresh(), onRefresh?.()]).finally(() => setPulling(false));
                }}
                tintColor={c.accent}
                colors={[c.accent]}
                progressBackgroundColor={c.surface}
              />
            ) : undefined
          }>
          {showConnection && <ConnectionProblem />}
          {children}
        </ScrollView>
      ) : (
        <View
          style={[
            styles.nonScrollBody,
            { gap },
            resolvedMaxWidth ? { maxWidth: resolvedMaxWidth } : undefined,
            paddingHorizontal,
            contentStyle,
          ]}>
          {showConnection && <ConnectionProblem />}
          {children}
        </View>
      )}
    </View>
  );
}

const styles = StyleSheet.create({
  screen: { flex: 1 },
  header: { borderBottomWidth: StyleSheet.hairlineWidth },
  headerRow: {
    width: '100%',
    alignSelf: 'center',
    flexDirection: 'row',
    alignItems: 'center',
    minHeight: 64,
    paddingVertical: 8,
    columnGap: 10,
  },
  headerRowCompact: {
    minHeight: 54,
    paddingVertical: 4,
  },
  headerIcon: {
    width: TOUCH_TARGET,
    height: TOUCH_TARGET,
    borderRadius: 14,
    alignItems: 'center',
    justifyContent: 'center',
  },
  title: {
    flex: 1,
    fontSize: 25,
    lineHeight: 31,
    fontWeight: '800',
    letterSpacing: -0.6,
  },
  titleCompact: {
    fontSize: 21,
    lineHeight: 26,
    letterSpacing: -0.4,
  },
  badge: {
    minHeight: TOUCH_TARGET,
    paddingHorizontal: 12,
    borderRadius: 24,
    flexDirection: 'row',
    alignItems: 'center',
    justifyContent: 'center',
    gap: 6,
  },
  badgeText: { flexShrink: 1, fontSize: 12, fontWeight: '700' },
  statusDot: { width: 7, height: 7, borderRadius: 4 },
  content: { width: '100%', alignSelf: 'center', paddingTop: 16 },
  nonScrollBody: { flex: 1, width: '100%', alignSelf: 'center', paddingTop: 12 },
});
