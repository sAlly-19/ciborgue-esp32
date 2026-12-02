import { Ionicons } from '@expo/vector-icons';
import { type ComponentProps, type ReactNode, useEffect, useState } from 'react';
import { AccessibilityInfo, Animated, StyleSheet, Text, View } from 'react-native';
import { usePalette } from '../theme';

export function Txt({
  children,
  muted,
  style,
  numberOfLines,
  ellipsizeMode,
  maxFontSizeMultiplier,
  adjustsFontSizeToFit,
}: {
  children: ReactNode;
  muted?: boolean;
  style?: ComponentProps<typeof Text>['style'];
  numberOfLines?: number;
  ellipsizeMode?: ComponentProps<typeof Text>['ellipsizeMode'];
  maxFontSizeMultiplier?: number;
  adjustsFontSizeToFit?: boolean;
}) {
  const c = usePalette();
  return (
    <Text
      numberOfLines={numberOfLines}
      ellipsizeMode={ellipsizeMode}
      maxFontSizeMultiplier={maxFontSizeMultiplier}
      adjustsFontSizeToFit={adjustsFontSizeToFit}
      style={[styles.text, { color: muted ? c.muted : c.text }, style]}>
      {children}
    </Text>
  );
}

export function Notice({ text, failed }: { text: string; failed?: boolean }) {
  const c = usePalette();
  return text ? (
    <View accessibilityLiveRegion="polite" style={[styles.notice, { backgroundColor: failed ? c.dangerTint : c.tint }]}>
      <Ionicons
        name={failed ? 'alert-circle-outline' : 'information-circle-outline'}
        size={20}
        color={failed ? c.danger : c.accent}
      />
      <Txt style={{ flex: 1, color: failed ? c.danger : c.text }}>{text}</Txt>
    </View>
  ) : null;
}

export function Skeleton() {
  const c = usePalette();
  const [opacity] = useState(() => new Animated.Value(0.6));
  const [reduced, setReduced] = useState(true);

  useEffect(() => {
    let mounted = true;
    void AccessibilityInfo.isReduceMotionEnabled()
      .then(value => {
        if (mounted) setReduced(value);
      })
      .catch(() => {});
    const sub = AccessibilityInfo.addEventListener('reduceMotionChanged', setReduced);
    return () => {
      mounted = false;
      sub.remove();
    };
  }, []);

  useEffect(() => {
    if (reduced) {
      opacity.setValue(0.65);
      return;
    }
    const animation = Animated.loop(
      Animated.sequence([
        Animated.timing(opacity, { toValue: 1, duration: 650, useNativeDriver: true }),
        Animated.timing(opacity, { toValue: 0.5, duration: 650, useNativeDriver: true }),
      ]),
    );
    animation.start();
    return () => animation.stop();
  }, [opacity, reduced]);

  return (
    <Animated.View accessibilityLabel="Carregando" style={{ opacity, gap: 10 }}>
      {[92, 68, 83].map(width => (
        <View key={width} style={{ backgroundColor: c.line, height: 16, borderRadius: 8, width: `${width}%` }} />
      ))}
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  text: { fontSize: 15, lineHeight: 22 },
  notice: { padding: 12, borderRadius: 12, gap: 9, flexDirection: 'row', alignItems: 'flex-start' },
});
