import { useEffect, useState } from 'react';
import { AccessibilityInfo, Animated, Image, StyleSheet, Text, View } from 'react-native';
import { facePreviews } from '../constants/face-previews';
import { Txt, usePalette } from './ui';

export interface RobotFacePreviewProps {
  stateId?: string;
  stateLabel?: string;
  emotionId?: string;
  emotionLabel?: string;
  hasDraft: boolean;
  unconfirmed?: boolean;
}

export function RobotFacePreview({
  stateId,
  stateLabel,
  emotionId,
  emotionLabel,
  hasDraft,
  unconfirmed,
}: RobotFacePreviewProps) {
  const c = usePalette();
  const [pulse] = useState(() => new Animated.Value(1));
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
    if (reduced || (!emotionId && !stateId)) return;
    pulse.setValue(0.95);
    const anim = Animated.timing(pulse, {
      toValue: 1,
      duration: 160,
      useNativeDriver: true,
    });
    anim.start();
    return () => anim.stop();
  }, [emotionId, pulse, reduced, stateId]);

  const hasSelection = Boolean(emotionLabel || stateLabel);
  const previewSource = (emotionId && facePreviews[emotionId]) || facePreviews.NEUTRAL;
  const bezelColor = c.dark ? '#dfe7eb' : '#d4dfe4';

  const summaryLabel = hasSelection
    ? `Prévia da expressão: ${emotionLabel ?? stateLabel}${stateLabel ? `, estado ${stateLabel}` : ''}${hasDraft ? ', rascunho não aplicado' : ''}`
    : 'Nenhuma expressão carregada. Toque em um estado ou emoção abaixo.';

  return (
    <View
      accessibilityRole="summary"
      accessibilityLabel={summaryLabel}
      style={[
        styles.container,
        {
          backgroundColor: c.bg,
          borderColor: hasDraft ? c.accent : c.line,
        },
      ]}>
      <Animated.View style={[styles.bezel, { backgroundColor: bezelColor, transform: [{ scale: pulse }] }]}>
        <View style={styles.screen}>
          {previewSource ? (
            <Image
              source={previewSource}
              resizeMode="cover"
              accessibilityIgnoresInvertColors
              style={[styles.faceImage, { opacity: hasSelection ? 1 : 0.45 }]}
            />
          ) : (
            <View style={styles.fallbackEyes}>
              <View style={styles.fallbackEye} />
              <View style={styles.fallbackEye} />
            </View>
          )}
        </View>
      </Animated.View>

      <View style={styles.meta}>
        {!hasSelection ? (
          <>
            <Txt style={styles.headline}>Escolha um rosto</Txt>
            <Txt muted style={styles.detail}>
              Toque em um estado ou emoção abaixo
            </Txt>
          </>
        ) : (
          <>
            <View style={styles.headlineRow}>
              <Txt style={styles.headline}>{emotionLabel || stateLabel}</Txt>
              {hasDraft && (
                <View style={[styles.draftPill, { backgroundColor: c.tint }]}>
                  <Text style={[styles.draftText, { color: c.accent }]}>Rascunho</Text>
                </View>
              )}
            </View>
            <Txt muted style={styles.detail}>
              {stateLabel ? `Estado: ${stateLabel}` : 'Selecione um estado abaixo'}
              {unconfirmed ? ' · Não confirmado' : ''}
            </Txt>
          </>
        )}
      </View>
    </View>
  );
}

const styles = StyleSheet.create({
  container: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: 14,
    padding: 12,
    borderRadius: 16,
    borderWidth: StyleSheet.hairlineWidth,
  },
  bezel: {
    width: 84,
    height: 68,
    borderRadius: 16,
    padding: 3,
    borderWidth: 1,
    borderColor: '#b7c7cf',
  },
  screen: {
    flex: 1,
    borderRadius: 12,
    backgroundColor: '#060a12',
    overflow: 'hidden',
    alignItems: 'center',
    justifyContent: 'center',
  },
  faceImage: {
    width: '100%',
    height: '100%',
  },
  fallbackEyes: {
    flexDirection: 'row',
    gap: 8,
  },
  fallbackEye: {
    width: 14,
    height: 12,
    borderRadius: 5,
    backgroundColor: '#5ceeff',
  },
  meta: {
    flex: 1,
    minWidth: 0,
    gap: 3,
  },
  headlineRow: {
    flexDirection: 'row',
    alignItems: 'center',
    flexWrap: 'wrap',
    gap: 8,
  },
  headline: {
    fontSize: 16,
    lineHeight: 22,
    fontWeight: '800',
  },
  draftPill: {
    paddingHorizontal: 8,
    paddingVertical: 2,
    borderRadius: 999,
  },
  draftText: {
    fontSize: 11,
    lineHeight: 15,
    fontWeight: '800',
  },
  detail: {
    fontSize: 13,
    lineHeight: 18,
  },
});
