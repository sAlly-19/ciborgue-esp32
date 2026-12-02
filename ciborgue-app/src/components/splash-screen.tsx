import * as SplashScreen from 'expo-splash-screen';
import { useEffect, useRef, useState } from 'react';
import { AccessibilityInfo, Animated, Easing, StyleSheet, Text, View } from 'react-native';

export function SplashMotion({ onFinish }: { onFinish: () => void }) {
  const [exiting, setExiting] = useState(false);
  const finished = useRef(false);

  const [containerOpacity] = useState(() => new Animated.Value(1));
  const [emblemOpacity] = useState(() => new Animated.Value(0));
  const [emblemScale] = useState(() => new Animated.Value(0.9));
  const [haloOpacity] = useState(() => new Animated.Value(0));
  const [haloScale] = useState(() => new Animated.Value(0.85));
  const [eyeScaleY] = useState(() => new Animated.Value(1));
  const [textOpacity] = useState(() => new Animated.Value(0));
  const [textTranslateY] = useState(() => new Animated.Value(10));

  useEffect(() => {
    void SplashScreen.hideAsync?.().catch(() => {});

    let active = true;
    let running: Animated.CompositeAnimation | undefined;
    let holdTimer: ReturnType<typeof setTimeout> | undefined;

    const complete = () => {
      if (active && !finished.current) {
        finished.current = true;
        onFinish();
      }
    };

    void AccessibilityInfo.isReduceMotionEnabled()
      .catch(() => false)
      .then(reduced => {
        if (!active) return;

        if (reduced) {
          emblemOpacity.setValue(1);
          emblemScale.setValue(1);
          haloOpacity.setValue(0.22);
          haloScale.setValue(1);
          eyeScaleY.setValue(1);
          textOpacity.setValue(1);
          textTranslateY.setValue(0);

          holdTimer = setTimeout(() => {
            if (!active) return;
            setExiting(true);
            running = Animated.timing(containerOpacity, {
              toValue: 0,
              duration: 200,
              useNativeDriver: true,
            });
            running.start(complete);
          }, 220);
          return;
        }

        const easeOut = Easing.out(Easing.exp);
        const enterEmblem = Animated.parallel([
          Animated.timing(emblemOpacity, {
            toValue: 1,
            duration: 360,
            easing: easeOut,
            useNativeDriver: true,
          }),
          Animated.timing(emblemScale, {
            toValue: 1,
            duration: 360,
            easing: easeOut,
            useNativeDriver: true,
          }),
          Animated.timing(haloOpacity, {
            toValue: 0.28,
            duration: 420,
            easing: easeOut,
            useNativeDriver: true,
          }),
          Animated.timing(haloScale, {
            toValue: 1,
            duration: 420,
            easing: easeOut,
            useNativeDriver: true,
          }),
        ]);

        const blinkAndBrand = Animated.parallel([
          Animated.sequence([
            Animated.delay(60),
            Animated.timing(eyeScaleY, {
              toValue: 0.12,
              duration: 90,
              easing: Easing.in(Easing.cubic),
              useNativeDriver: true,
            }),
            Animated.timing(eyeScaleY, {
              toValue: 1,
              duration: 140,
              easing: Easing.out(Easing.cubic),
              useNativeDriver: true,
            }),
          ]),
          Animated.parallel([
            Animated.timing(textOpacity, {
              toValue: 1,
              duration: 320,
              easing: Easing.out(Easing.cubic),
              useNativeDriver: true,
            }),
            Animated.timing(textTranslateY, {
              toValue: 0,
              duration: 320,
              easing: easeOut,
              useNativeDriver: true,
            }),
          ]),
        ]);

        running = Animated.sequence([enterEmblem, blinkAndBrand, Animated.delay(220)]);
        running.start(({ finished: completed }) => {
          if (!active || !completed) return;
          setExiting(true);
          running = Animated.parallel([
            Animated.timing(containerOpacity, {
              toValue: 0,
              duration: 250,
              easing: Easing.in(Easing.cubic),
              useNativeDriver: true,
            }),
            Animated.timing(emblemScale, {
              toValue: 1.04,
              duration: 250,
              easing: Easing.in(Easing.cubic),
              useNativeDriver: true,
            }),
          ]);
          running.start(complete);
        });
      });

    return () => {
      active = false;
      clearTimeout(holdTimer);
      running?.stop();
    };
  }, [
    containerOpacity,
    emblemOpacity,
    emblemScale,
    eyeScaleY,
    haloOpacity,
    haloScale,
    onFinish,
    textOpacity,
    textTranslateY,
  ]);

  return (
    <Animated.View
      pointerEvents={exiting ? 'none' : 'auto'}
      accessibilityLabel="Tela de abertura Ciborgue"
      style={[styles.overlay, { opacity: containerOpacity }]}>
      <View style={styles.center}>
        <Animated.View
          style={[
            styles.halo,
            { opacity: haloOpacity, transform: [{ scale: haloScale }] },
          ]}
        />
        <Animated.View
          style={[
            styles.bezel,
            { opacity: emblemOpacity, transform: [{ scale: emblemScale }] },
          ]}>
          <View style={styles.visor}>
            <View style={styles.eyesRow}>
              <Animated.View style={[styles.eye, { transform: [{ scaleY: eyeScaleY }] }]}>
                <View style={styles.eyeHighlightLarge} />
                <View style={styles.eyeHighlightSmall} />
              </Animated.View>
              <Animated.View style={[styles.eye, { transform: [{ scaleY: eyeScaleY }] }]}>
                <View style={styles.eyeHighlightLarge} />
                <View style={styles.eyeHighlightSmall} />
              </Animated.View>
            </View>
            <View style={styles.smile} />
          </View>
        </Animated.View>

        <Animated.View
          style={[
            styles.brandBlock,
            { opacity: textOpacity, transform: [{ translateY: textTranslateY }] },
          ]}>
          <Text style={styles.title}>Ciborgue</Text>
          <Text style={styles.subtitle}>Café - Sistemas &amp; Softwares</Text>
        </Animated.View>
      </View>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  overlay: {
    position: 'absolute',
    top: 0,
    right: 0,
    bottom: 0,
    left: 0,
    zIndex: 100,
    backgroundColor: '#101518',
    alignItems: 'center',
    justifyContent: 'center',
  },
  center: {
    alignItems: 'center',
    justifyContent: 'center',
  },
  halo: {
    position: 'absolute',
    width: 196,
    height: 196,
    borderRadius: 98,
    backgroundColor: '#5ceeff',
  },
  bezel: {
    width: 132,
    height: 132,
    borderRadius: 34,
    padding: 9,
    backgroundColor: '#edf2f5',
    borderWidth: 1,
    borderColor: '#cbd6dc',
  },
  visor: {
    flex: 1,
    borderRadius: 24,
    backgroundColor: '#132030',
    borderWidth: 2,
    borderColor: '#1e3044',
    alignItems: 'center',
    justifyContent: 'center',
    gap: 10,
  },
  eyesRow: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: 16,
    marginTop: 6,
  },
  eye: {
    width: 30,
    height: 26,
    borderRadius: 10,
    backgroundColor: '#5ceeff',
    borderWidth: 1,
    borderColor: '#a6f7ff',
    overflow: 'hidden',
  },
  eyeHighlightLarge: {
    position: 'absolute',
    top: 4,
    left: 5,
    width: 8,
    height: 7,
    borderRadius: 4,
    backgroundColor: '#e9feff',
    opacity: 0.9,
  },
  eyeHighlightSmall: {
    position: 'absolute',
    bottom: 4,
    right: 5,
    width: 4,
    height: 4,
    borderRadius: 2,
    backgroundColor: '#e9feff',
    opacity: 0.85,
  },
  smile: {
    width: 28,
    height: 10,
    borderBottomWidth: 3.5,
    borderLeftWidth: 1.5,
    borderRightWidth: 1.5,
    borderColor: '#5ceeff',
    borderBottomLeftRadius: 18,
    borderBottomRightRadius: 18,
    marginTop: -2,
  },
  brandBlock: {
    marginTop: 22,
    alignItems: 'center',
    gap: 4,
  },
  title: {
    fontSize: 28,
    lineHeight: 34,
    fontWeight: '800',
    letterSpacing: -0.6,
    color: '#f0f7f8',
  },
  subtitle: {
    fontSize: 12,
    lineHeight: 16,
    fontWeight: '600',
    color: '#8ca3ad',
  },
});
