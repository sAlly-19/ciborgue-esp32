import { Ionicons } from '@expo/vector-icons';
import { useEffect, type ReactNode } from 'react';
import { KeyboardAvoidingView, Modal, Platform, Pressable, ScrollView, StyleSheet, View } from 'react-native';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { resolveSheetMode, TOUCH_TARGET } from '../constants/layout';
import { useResponsive } from '../hooks/use-responsive';
import { useConnectionValue } from '../stores/robot';
import { FeedbackLayer } from './feedback';
import { useFeedback } from './feedback-context';
import { Notice, Row, Txt, usePalette } from './ui';

export function Sheet({
  title,
  children,
  onClose,
  busy,
  presentation = 'auto',
  scrollable = true,
  offlineMessage = 'Ciborgue offline. Você pode continuar editando e enviar quando reconectar.',
}: {
  title: string;
  children: ReactNode;
  onClose: () => void;
  busy?: boolean;
  presentation?: 'auto' | 'sheet' | 'dialog';
  scrollable?: boolean;
  offlineMessage?: string;
}) {
  const c = usePalette();
  const insets = useSafeAreaInsets();
  const responsive = useResponsive();
  const mode = resolveSheetMode(responsive, presentation);
  const { width, height } = responsive;
  const online = useConnectionValue(s => s.online);
  const feedback = useFeedback();
  const registerSheet = feedback?.registerSheet;

  useEffect(() => registerSheet?.(), [registerSheet]);

  const close = () => {
    if (!busy) onClose();
  };
  const back = () => {
    if (feedback?.confirmation) feedback.setConfirmation(null);
    else close();
  };

  const isBottom = mode === 'bottom';
  const isSide = mode === 'side';
  const isCompactDialog = mode === 'compact-dialog';

  const overlayStyle = isBottom
    ? styles.overlayBottom
    : isSide
      ? styles.overlaySide
      : isCompactDialog
        ? [
            styles.overlayDialog,
            {
              paddingTop: insets.top + 8,
              paddingBottom: insets.bottom + 8,
              paddingLeft: insets.left + 12,
              paddingRight: insets.right + 12,
            },
          ]
        : [
            styles.overlayDialog,
            {
              paddingTop: Math.max(20, insets.top + 12),
              paddingBottom: Math.max(20, insets.bottom + 12),
              paddingLeft: Math.max(20, insets.left + 12),
              paddingRight: Math.max(20, insets.right + 12),
            },
          ];

  const containerStyle = isBottom
    ? [
        styles.sheetBottom,
        {
          backgroundColor: c.surface,
          maxHeight: height * 0.88,
          paddingBottom: Math.max(18, insets.bottom),
          paddingLeft: Math.max(20, insets.left + 16),
          paddingRight: Math.max(20, insets.right + 16),
        },
      ]
    : isSide
      ? [
          styles.sheetSide,
          {
            backgroundColor: c.surface,
            width: Math.min(440, Math.max(360, width * 0.46)),
            paddingTop: Math.max(18, insets.top + 12),
            paddingBottom: Math.max(18, insets.bottom + 12),
            paddingRight: Math.max(20, insets.right + 16),
          },
        ]
      : isCompactDialog
        ? [
            styles.sheetCompactDialog,
            {
              backgroundColor: c.surface,
              maxHeight: Math.max(220, height - insets.top - insets.bottom - 16),
            },
          ]
        : [
            styles.sheetDialog,
            {
              backgroundColor: c.surface,
              maxHeight: Math.min(height * 0.85, height - insets.top - insets.bottom - 32),
            },
          ];

  return (
    <Modal visible transparent animationType={isBottom ? 'slide' : 'fade'} onRequestClose={back} statusBarTranslucent>
      <KeyboardAvoidingView
        behavior={Platform.OS === 'ios' ? 'padding' : undefined}
        style={[styles.overlay, overlayStyle]}>
        <Pressable style={StyleSheet.absoluteFill} onPress={close} accessible={false} />
        <View
          accessibilityViewIsModal
          accessibilityElementsHidden={!!feedback?.confirmation}
          importantForAccessibility={feedback?.confirmation ? 'no-hide-descendants' : 'auto'}
          style={containerStyle}>
          {isBottom && <View style={[styles.handle, { backgroundColor: c.line }]} />}
          <Row>
            <Txt style={[styles.title, isCompactDialog && styles.titleCompact]}>{title}</Txt>
            <Pressable
              accessibilityRole="button"
              accessibilityLabel="Fechar painel"
              accessibilityState={{ disabled: busy }}
              disabled={busy}
              onPress={close}
              style={[styles.close, { backgroundColor: c.bg, opacity: busy ? 0.5 : 1 }]}>
              <Ionicons name="close" size={22} color={c.text} />
            </Pressable>
          </Row>
          {scrollable ? (
            <ScrollView keyboardShouldPersistTaps="handled" contentContainerStyle={styles.content}>
              {!online && <Notice failed text={offlineMessage} />}
              {children}
            </ScrollView>
          ) : (
            <View style={styles.nonScrollContent}>
              {!online && <Notice failed text={offlineMessage} />}
              {children}
            </View>
          )}
        </View>
        <FeedbackLayer inSheet />
      </KeyboardAvoidingView>
    </Modal>
  );
}

const styles = StyleSheet.create({
  overlay: { flex: 1, backgroundColor: '#07121799' },
  overlayBottom: { justifyContent: 'flex-end', alignItems: 'center' },
  overlaySide: { justifyContent: 'flex-start', alignItems: 'flex-end' },
  overlayDialog: { justifyContent: 'center', alignItems: 'center' },
  sheetBottom: {
    borderTopLeftRadius: 26,
    borderTopRightRadius: 26,
    width: '100%',
    maxWidth: 640,
    padding: 20,
    paddingTop: 10,
    gap: 12,
  },
  sheetSide: {
    height: '100%',
    borderTopLeftRadius: 24,
    borderBottomLeftRadius: 24,
    paddingLeft: 20,
    gap: 12,
  },
  sheetDialog: {
    width: '100%',
    maxWidth: 520,
    borderRadius: 24,
    padding: 22,
    gap: 12,
  },
  sheetCompactDialog: {
    width: '100%',
    maxWidth: 560,
    borderRadius: 20,
    padding: 14,
    gap: 10,
  },
  handle: { width: 36, height: 4, borderRadius: 2, alignSelf: 'center' },
  close: {
    width: TOUCH_TARGET,
    height: TOUCH_TARGET,
    borderRadius: TOUCH_TARGET / 2,
    alignItems: 'center',
    justifyContent: 'center',
  },
  title: { flex: 1, fontSize: 22, lineHeight: 28, fontWeight: '800' },
  titleCompact: { fontSize: 19, lineHeight: 24 },
  content: { gap: 14, paddingBottom: 6 },
  nonScrollContent: { flexShrink: 1, gap: 12 },
});
