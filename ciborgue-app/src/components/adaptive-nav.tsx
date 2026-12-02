import { Ionicons } from '@expo/vector-icons';
import { Pressable, ScrollView, StyleSheet, Text, View } from 'react-native';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { NAV_DIMENSIONS, TOUCH_TARGET } from '../constants/layout';
import { useResponsive } from '../hooks/use-responsive';
import { useTelemetry } from '../stores/robot';
import { Dock, dockTabs, resolveNavState, type TabBarProps } from './dock';
import { usePalette } from './theme';
import { ConnectionLine } from './ui';

export function AdaptiveNavigation(props: TabBarProps) {
  const { navMode } = useResponsive();
  if (navMode === 'sidebar') return <NavigationSidebar {...props} />;
  if (navMode === 'rail') return <NavigationRail {...props} />;
  return <Dock {...props} />;
}

function NavigationRail({ state, navigation }: TabBarProps) {
  const c = usePalette();
  const insets = useSafeAreaInsets();
  const { isShortHeight } = useResponsive();
  const snapshot = useTelemetry();
  const { current, selectedIndex, hasActiveTimer } = resolveNavState(state, snapshot);
  const railWidth = (isShortHeight ? NAV_DIMENSIONS.railCompactWidth : NAV_DIMENSIONS.railWidth) + insets.left;
  const badgeColor = c.dark ? '#f5c16a' : '#a95d00';

  return (
    <View
      accessibilityRole="tablist"
      style={[
        styles.rail,
        {
          width: railWidth,
          paddingLeft: insets.left,
          paddingTop: insets.top + (isShortHeight ? 8 : 14),
          paddingBottom: Math.max(12, insets.bottom + 8),
          backgroundColor: c.surface,
          borderRightColor: c.line,
        },
      ]}>
      <ScrollView
        showsVerticalScrollIndicator={false}
        contentContainerStyle={[
          styles.railScroll,
          {
            justifyContent: isShortHeight ? 'space-evenly' : 'flex-start',
            gap: isShortHeight ? 6 : 12,
          },
        ]}>
        {dockTabs.map((tab, index) => {
          const route = state.routes.find(item => item.name === tab.name);
          if (!route) return null;
          const focused = current === tab.name;
          const selected = index === selectedIndex;
          const hasBadge = tab.name === 'tempo' && hasActiveTimer;
          const accessibilityLabel = hasBadge ? `${tab.title} (Atividade ativa)` : tab.title;
          const fg = selected ? c.accent : c.muted;

          return (
            <Pressable
              key={route.key}
              accessibilityRole="tab"
              accessibilityLabel={accessibilityLabel}
              accessibilityState={{ selected }}
              onLongPress={() => navigation.emit({ type: 'tabLongPress', target: route.key })}
              onPress={() => {
                const event = navigation.emit({ type: 'tabPress', target: route.key, canPreventDefault: true });
                if (!focused && !event.defaultPrevented) navigation.navigate(route.name);
              }}
              style={({ pressed }) => [styles.railItem, { opacity: pressed ? 0.72 : 1 }]}>
              <View
                style={[
                  styles.railPill,
                  isShortHeight && styles.railPillCompact,
                  selected && { backgroundColor: c.tint },
                ]}>
                <Ionicons name={tab.icon} size={22} color={fg} />
                {hasBadge && (
                  <View
                    accessibilityLabel="Atividade ativa"
                    style={[styles.railBadge, { backgroundColor: badgeColor, borderColor: c.surface }]}
                  />
                )}
              </View>
              <Text
                numberOfLines={1}
                maxFontSizeMultiplier={1.2}
                style={[styles.railLabel, { color: selected ? c.text : c.muted, fontWeight: selected ? '800' : '600' }]}>
                {tab.title}
              </Text>
            </Pressable>
          );
        })}
      </ScrollView>
    </View>
  );
}

function NavigationSidebar({ state, navigation }: TabBarProps) {
  const c = usePalette();
  const insets = useSafeAreaInsets();
  const snapshot = useTelemetry();
  const { current, selectedIndex, hasActiveTimer } = resolveNavState(state, snapshot);
  const badgeColor = c.dark ? '#f5c16a' : '#a95d00';

  return (
    <View
      accessibilityRole="tablist"
      style={[
        styles.sidebar,
        {
          width: NAV_DIMENSIONS.sidebarWidth + insets.left,
          paddingLeft: insets.left + 14,
          paddingRight: 14,
          paddingTop: insets.top + 18,
          paddingBottom: Math.max(16, insets.bottom + 12),
          backgroundColor: c.surface,
          borderRightColor: c.line,
        },
      ]}>
      <View style={styles.brandRow}>
        <View style={[styles.brandIcon, { backgroundColor: c.tint }]}>
          <Ionicons name="hardware-chip-outline" size={20} color={c.accent} />
        </View>
        <Text numberOfLines={1} style={[styles.brandText, { color: c.text }]}>
          Ciborgue
        </Text>
      </View>

      <ScrollView showsVerticalScrollIndicator={false} contentContainerStyle={styles.sidebarList}>
        {dockTabs.map((tab, index) => {
          const route = state.routes.find(item => item.name === tab.name);
          if (!route) return null;
          const focused = current === tab.name;
          const selected = index === selectedIndex;
          const hasBadge = tab.name === 'tempo' && hasActiveTimer;
          const accessibilityLabel = hasBadge ? `${tab.title} (Atividade ativa)` : tab.title;
          const fg = selected ? c.accent : c.muted;

          return (
            <Pressable
              key={route.key}
              accessibilityRole="tab"
              accessibilityLabel={accessibilityLabel}
              accessibilityState={{ selected }}
              onLongPress={() => navigation.emit({ type: 'tabLongPress', target: route.key })}
              onPress={() => {
                const event = navigation.emit({ type: 'tabPress', target: route.key, canPreventDefault: true });
                if (!focused && !event.defaultPrevented) navigation.navigate(route.name);
              }}
              style={({ pressed }) => [
                styles.sidebarItem,
                selected && { backgroundColor: c.tint },
                { opacity: pressed ? 0.75 : 1 },
              ]}>
              <Ionicons name={tab.icon} size={22} color={fg} />
              <Text
                numberOfLines={1}
                maxFontSizeMultiplier={1.25}
                style={[styles.sidebarLabel, { color: selected ? c.text : c.muted, fontWeight: selected ? '800' : '600' }]}>
                {tab.title}
              </Text>
              {hasBadge && (
                <View
                  accessibilityLabel="Atividade ativa"
                  style={[styles.sidebarBadge, { backgroundColor: badgeColor }]}
                />
              )}
            </Pressable>
          );
        })}
      </ScrollView>

      <View style={[styles.sidebarFooter, { borderTopColor: c.line }]}>
        <ConnectionLine onPress={() => navigation.navigate('configuracoes')} />
      </View>
    </View>
  );
}

const styles = StyleSheet.create({
  rail: {
    borderRightWidth: StyleSheet.hairlineWidth,
  },
  railScroll: {
    flexGrow: 1,
    alignItems: 'center',
    paddingHorizontal: 6,
  },
  railItem: {
    minWidth: TOUCH_TARGET,
    minHeight: TOUCH_TARGET,
    alignItems: 'center',
    justifyContent: 'center',
    gap: 4,
    paddingVertical: 2,
  },
  railPill: {
    width: 56,
    height: 36,
    borderRadius: 18,
    alignItems: 'center',
    justifyContent: 'center',
  },
  railPillCompact: {
    width: 48,
    height: 32,
    borderRadius: 16,
  },
  railBadge: {
    position: 'absolute',
    top: 4,
    right: 11,
    width: 9,
    height: 9,
    borderRadius: 4.5,
    borderWidth: 1.5,
  },
  railLabel: {
    fontSize: 11,
    lineHeight: 14,
  },
  sidebar: {
    borderRightWidth: StyleSheet.hairlineWidth,
    gap: 16,
  },
  brandRow: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: 10,
    paddingHorizontal: 6,
    paddingBottom: 4,
  },
  brandIcon: {
    width: 38,
    height: 38,
    borderRadius: 12,
    alignItems: 'center',
    justifyContent: 'center',
  },
  brandText: {
    fontSize: 20,
    lineHeight: 26,
    fontWeight: '800',
    letterSpacing: -0.4,
    flexShrink: 1,
  },
  sidebarList: {
    gap: 6,
  },
  sidebarItem: {
    minHeight: 50,
    borderRadius: 14,
    paddingHorizontal: 14,
    flexDirection: 'row',
    alignItems: 'center',
    gap: 12,
  },
  sidebarLabel: {
    flex: 1,
    fontSize: 15,
    lineHeight: 20,
  },
  sidebarBadge: {
    width: 9,
    height: 9,
    borderRadius: 4.5,
  },
  sidebarFooter: {
    borderTopWidth: StyleSheet.hairlineWidth,
    paddingTop: 12,
    alignItems: 'flex-start',
  },
});
