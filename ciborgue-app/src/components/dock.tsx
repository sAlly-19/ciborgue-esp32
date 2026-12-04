import { Ionicons } from '@expo/vector-icons';
import type { Tabs } from 'expo-router';
import { useEffect, useState, type ComponentProps } from 'react';
import { AccessibilityInfo, Animated, Keyboard, Pressable, StyleSheet, Text, View } from 'react-native';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { NAV_DIMENSIONS, TOUCH_TARGET } from '../constants/layout';
import { useResponsive } from '../hooks/use-responsive';
import { useTelemetry } from '../stores/robot';
import { usePalette } from './theme';
import type { IconName } from './ui';

export const dockTabs: { name: string; title: string; icon: IconName }[] = [
  { name: 'index', title: 'Início', icon: 'home-outline' },
  { name: 'tempo', title: 'Rotina', icon: 'time-outline' },
  { name: 'chat', title: 'IA', icon: 'sparkles-outline' },
  { name: 'configuracoes', title: 'Ajustes', icon: 'settings-outline' },
];

export const parentTab: Record<string, string> = {
  leds: 'index',
  expressoes: 'index',
  cameras: 'index',
  rede: 'index',
  memoria: 'tempo',
  avancado: 'configuracoes',
  bluetooth: 'configuracoes',
};

export type TabBarProps = Parameters<NonNullable<ComponentProps<typeof Tabs>['tabBar']>>[0];

export function resolveNavState(
  state: TabBarProps['state'],
  snapshot: ReturnType<typeof useTelemetry>,
) {
  const current = state.routes[state.index]?.name;
  const selectedName = (current && parentTab[current]) ?? current;
  const selectedIndex = dockTabs.findIndex(tab => tab.name === selectedName);
  const hasActiveTimer = Boolean(
    snapshot?.data?.timerTotal || snapshot?.data?.pomo || snapshot?.data?.ringing,
  );
  return { current, selectedName, selectedIndex, hasActiveTimer };
}

export function Dock({ state, navigation }: TabBarProps) {
  const c = usePalette();
  const insets = useSafeAreaInsets();
  const { isExtraNarrow } = useResponsive();
  const snapshot = useTelemetry();
  const { current, selectedIndex, hasActiveTimer } = resolveNavState(state, snapshot);

  const [keyboard, setKeyboard] = useState(() => Keyboard.isVisible());
  const [reduced, setReduced] = useState(true);
  useEffect(() => {
    let mounted = true;
    void AccessibilityInfo.isReduceMotionEnabled()
      .then(value => {
        if (mounted) setReduced(value);
      })
      .catch(() => {});
    const motion = AccessibilityInfo.addEventListener('reduceMotionChanged', setReduced);
    const show = Keyboard.addListener('keyboardDidShow', () => setKeyboard(true));
    const hide = Keyboard.addListener('keyboardDidHide', () => setKeyboard(false));
    return () => {
      mounted = false;
      motion.remove();
      show.remove();
      hide.remove();
    };
  }, []);

  const [width, setWidth] = useState(0);
  const [slotWeights] = useState(() => dockTabs.map(() => new Animated.Value(1)));
  const [pillLeft] = useState(() => new Animated.Value(0));
  const [pillWidth] = useState(() => new Animated.Value(0));
  const compact = Math.max(44, Math.floor(width * 0.202));
  const expanded = Math.max(44, width - compact * 3);

  useEffect(() => {
    const widths = slotWeights.map((_, index) => (index === selectedIndex ? expanded : compact));
    const targets = [
      ...slotWeights.map((value, index) => [value, widths[index]] as const),
      [pillLeft, compact * Math.max(0, selectedIndex)] as const,
      [pillWidth, expanded] as const,
    ];
    if (reduced || !width || keyboard) {
      targets.forEach(([value, target]) => value.setValue(target));
      return;
    }
    const animation = Animated.parallel(
      targets.map(([value, target]) =>
        Animated.timing(value, { toValue: target, duration: 240, useNativeDriver: false }),
      ),
    );
    animation.start();
    return () => animation.stop();
  }, [compact, expanded, keyboard, pillLeft, pillWidth, reduced, selectedIndex, slotWeights, width]);

  if (keyboard) return null;
  const pill = c.accent;
  const selectedInk = c.ink;
  const sideInset = isExtraNarrow ? 10 : 16;

  return (
    <View
      pointerEvents="box-none"
      style={[
        styles.base,
        {
          paddingBottom: insets.bottom + 8,
          paddingLeft: insets.left + sideInset,
          paddingRight: insets.right + sideInset,
        },
      ]}>
      <View
        pointerEvents="auto"
        accessibilityRole="tablist"
        style={[
          styles.dock,
          {
            backgroundColor: c.dockBg,
            borderColor: c.dockBorder,
            shadowColor: c.dockShadow,
          },
        ]}>
        <View style={styles.track} onLayout={event => setWidth(event.nativeEvent.layout.width)}>
          {width > 0 && selectedIndex >= 0 && (
            <Animated.View
              pointerEvents="none"
              style={[
                styles.pill,
                {
                  left: pillLeft,
                  width: pillWidth,
                  backgroundColor: pill,
                  borderColor: c.dark ? '#a9f6ff' : '#1793a0',
                  boxShadow: c.dark ? '0px 0px 12px #61deed66' : '0px 2px 7px #00788633',
                },
              ]}
            />
          )}
          {dockTabs.map((tab, index) => {
            const route = state.routes.find(item => item.name === tab.name);
            if (!route) return null;
            const focused = current === tab.name;
            const selected = index === selectedIndex;
            const hasBadge = tab.name === 'tempo' && hasActiveTimer;
            return (
              <DockItem
                key={route.key}
                title={tab.title}
                icon={tab.icon}
                selected={selected}
                horizontal={expanded >= 88}
                width={width > 0 ? slotWeights[index] : undefined}
                foreground={selected && width > 0 ? selectedInk : c.muted}
                badge={hasBadge}
                badgeLabel="Atividade ativa"
                onLongPress={() => navigation.emit({ type: 'tabLongPress', target: route.key })}
                onPress={() => {
                  const event = navigation.emit({ type: 'tabPress', target: route.key, canPreventDefault: true });
                  if (!focused && !event.defaultPrevented) navigation.navigate(route.name);
                }}
              />
            );
          })}
        </View>
      </View>
    </View>
  );
}

function DockItem({
  icon,
  title,
  selected,
  horizontal,
  width,
  foreground,
  badge,
  badgeLabel,
  onPress,
  onLongPress,
}: {
  icon: IconName;
  title: string;
  selected: boolean;
  horizontal: boolean;
  width?: Animated.Value;
  foreground: string;
  badge?: boolean;
  badgeLabel?: string;
  onPress: () => void;
  onLongPress: () => void;
}) {
  const c = usePalette();
  const alongside = selected && horizontal;
  const accessibilityLabel = badge ? `${title} (${badgeLabel ?? 'Atividade ativa'})` : title;
  return (
    <Animated.View style={[styles.slot, width ? { width } : styles.unmeasured]}>
      <Pressable
        accessibilityRole="tab"
        accessibilityLabel={accessibilityLabel}
        accessibilityState={{ selected }}
        onPress={onPress}
        onLongPress={onLongPress}
        style={({ pressed }) => [styles.item, alongside && styles.horizontal, pressed && { opacity: 0.78 }]}>
        <View style={styles.icon}>
          <Ionicons name={icon} size={22} color={foreground} />
          {badge && (
            <View
              accessibilityLabel={badgeLabel}
              style={[
                styles.badge,
                { backgroundColor: c.dark ? '#f5c16a' : '#a95d00', borderColor: c.surface },
              ]}
            />
          )}
        </View>
        <Text
          numberOfLines={1}
          maxFontSizeMultiplier={1.3}
          style={[styles.label, { color: foreground }, alongside && styles.activeLabel]}>
          {title}
        </Text>
      </Pressable>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  base: {
    position: 'absolute',
    left: 0,
    right: 0,
    bottom: 0,
    alignItems: 'center',
    paddingTop: 6,
    backgroundColor: 'transparent',
  },
  dock: {
    width: '100%',
    maxWidth: NAV_DIMENSIONS.dockMaxWidth,
    borderWidth: 1,
    borderRadius: 32,
    padding: 5,
    shadowOpacity: 0.16,
    shadowRadius: 10,
    shadowOffset: { width: 0, height: 4 },
    elevation: 3,
  },
  track: { flexDirection: 'row', minHeight: 52 },
  pill: { position: 'absolute', top: 0, bottom: 0, borderRadius: 27, borderWidth: 1 },
  slot: { minWidth: 44 },
  unmeasured: { flex: 1 },
  item: {
    flex: 1,
    minHeight: Math.max(52, TOUCH_TARGET),
    paddingHorizontal: 3,
    alignItems: 'center',
    justifyContent: 'center',
    gap: 3,
  },
  horizontal: { flexDirection: 'row', gap: 5 },
  icon: { width: 24, height: 24, alignItems: 'center', justifyContent: 'center' },
  badge: { position: 'absolute', top: -2, right: -3, width: 9, height: 9, borderRadius: 4.5, borderWidth: 1.5 },
  label: { flexShrink: 1, fontSize: 11, lineHeight: 15, fontWeight: '600' },
  activeLabel: { fontSize: 13, lineHeight: 17, fontWeight: '800' },
});
