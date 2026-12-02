import { Ionicons } from '@expo/vector-icons';
import * as Haptics from 'expo-haptics';
import { useEffect, useRef, useState } from 'react';
import { ActivityIndicator, Keyboard, KeyboardAvoidingView, Platform, Pressable, ScrollView, StyleSheet, TextInput, View } from 'react-native';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { ack, ApiError, chatReply, proposalResolution, type MemoryProposal } from '../api/protocol';
import { useConfirm } from '../components/feedback-context';
import { Action, Grid, Notice, Screen, Txt, useAction, useDisabled, usePalette } from '../components/ui';
import { CHAT_BUBBLE_MAX_WIDTH, CHAT_MAX_WIDTH, TOUCH_TARGET } from '../constants/layout';
import { useResponsive } from '../hooks/use-responsive';
import { mutate, useConnectionValue, useRobot } from '../stores/robot';

type Message = { role: 'user' | 'robot'; text: string; id: string };
const quick = ['Como você está?', 'Que horas são?', 'Qual é a previsão do tempo?'];

export default function Chat() {
  const host = useConnectionValue(s => s.host);
  return <Conversation key={host} />;
}

function Conversation() {
  const confirm = useConfirm('danger');
  const insets = useSafeAreaInsets();
  const { isCompact, isShortHeight, navMode } = useResponsive();
  const scrollRef = useRef<ScrollView>(null);
  const [text, setText] = useState('');
  const [focused, setFocused] = useState(false);
  const [history, setHistory] = useState<Message[]>([]);
  const [sending, setSending] = useState(false);
  const [proposal, setProposal] = useState<MemoryProposal | null>(null);
  const [keyboardVisible, setKeyboardVisible] = useState(() => Keyboard.isVisible());
  const key = useRobot(s => s?.hasKey);
  const disabled = useDisabled();
  const a = useAction();
  const c = usePalette();

  useEffect(() => {
    const show = Keyboard.addListener('keyboardDidShow', () => setKeyboardVisible(true));
    const hide = Keyboard.addListener('keyboardDidHide', () => setKeyboardVisible(false));
    return () => {
      show.remove();
      hide.remove();
    };
  }, []);

  useEffect(() => {
    if (history.length > 0 || sending || proposal) {
      scrollRef.current?.scrollToEnd?.({ animated: true });
    }
  }, [history.length, proposal, sending]);

  function submit() {
    void a.run(async () => {
      const message = text.trim();
      if (!message) throw new ApiError('Digite uma mensagem.');
      setSending(true);
      try {
        const answer = await mutate('chat', { message }, chatReply, 30000);
        const now = Date.now();
        setHistory(previous => [
          ...previous,
          { role: 'user', text: message, id: `user-${now}` },
          ...(answer.proposal ? [] : [{ role: 'robot' as const, text: answer.text, id: `robot-${now + 1}` }]),
        ]);
        if (answer.proposal !== undefined) setProposal(answer.proposal);
        setText('');
      } finally {
        setSending(false);
      }
    }, 'Resposta recebida.');
  }

  function resolve(action: 'keep' | 'dismiss') {
    if (!proposal) return;
    void a.run(async () => {
      const result = await mutate('memory_proposal', { id: proposal.id, action }, proposalResolution);
      setProposal(null);
      setHistory(previous => [
        ...previous,
        {
          role: 'robot',
          text: result.resolved ? result.message : 'Esta proposta expirou ou já foi resolvida.',
          id: `proposal-${Date.now()}`,
        },
      ]);
    }, action === 'keep' ? 'Proposta processada.' : 'Proposta dispensada.');
  }

  const clearHistory = () =>
    confirm('Limpar histórico', 'Apagar a conversa local e o histórico mantido pelo Ciborgue?', () =>
      void a.run(async () => {
        const message = await mutate('clear_history', {}, ack);
        setHistory([]);
        setProposal(null);
        return message;
      }),
    );

  const canClear = !disabled && (history.length > 0 || proposal !== null);

  return (
    <Screen
      title="Chat"
      icon="sparkles-outline"
      scrollable={false}
      maxWidth={CHAT_MAX_WIDTH}
      headerAction={
        <Pressable
          accessibilityRole="button"
          accessibilityLabel="Limpar histórico"
          accessibilityState={{ disabled: !canClear }}
          disabled={!canClear}
          onPress={clearHistory}
          style={({ pressed }) => [
            styles.clearBtn,
            { backgroundColor: c.bg, opacity: !canClear ? 0.42 : pressed ? 0.7 : 1 },
          ]}>
          <Ionicons name="trash-outline" size={20} color={c.text} />
        </Pressable>
      }>
      <KeyboardAvoidingView style={styles.flex} behavior={Platform.OS === 'ios' ? 'padding' : undefined}>
        <Notice text={a.notice} failed={a.failed} />
        <ScrollView
          ref={scrollRef}
          style={styles.flex}
          keyboardShouldPersistTaps="handled"
          contentContainerStyle={[styles.timeline, history.length === 0 && styles.emptyTimeline]}>
          {key === false && (
            <Notice text="Configure a chave Gemini em Ajustes para usar o assistente online." />
          )}
          {history.length === 0 && (
            <View style={[styles.emptyBox, { backgroundColor: c.surface, borderColor: c.line }]}>
              <Ionicons name="sparkles-outline" size={24} color={c.accent} />
              <Txt muted style={styles.emptyText}>
                Envie uma mensagem para conversar com o Ciborgue.
              </Txt>
            </View>
          )}
          {history.map(item => (
            <View
              key={item.id}
              style={[
                styles.bubble,
                {
                  backgroundColor: item.role === 'user' ? c.accent : c.surface,
                  borderColor: item.role === 'user' ? c.accent : c.line,
                  borderWidth: item.role === 'user' ? 0 : StyleSheet.hairlineWidth,
                  alignSelf: item.role === 'user' ? 'flex-end' : 'flex-start',
                  maxWidth: isCompact ? '88%' : CHAT_BUBBLE_MAX_WIDTH,
                },
              ]}>
              <Txt style={{ color: item.role === 'user' ? c.ink : c.text }}>{item.text}</Txt>
            </View>
          ))}
          {proposal && (
            <View style={[styles.proposalCard, { backgroundColor: c.tint }]}>
              <Txt style={{ fontWeight: '800' }}>Guardar na memória?</Txt>
              <Txt>{proposal.fact}</Txt>
              <Grid minCell={120} maxColumns={2} gap={8}>
                <Action fill title="Guardar" active disabled={disabled || a.pending} onPress={() => resolve('keep')} />
                <Action fill title="Dispensar" disabled={disabled || a.pending} onPress={() => resolve('dismiss')} />
              </Grid>
            </View>
          )}
          {sending && (
            <View style={styles.thinking}>
              <ActivityIndicator size="small" color={c.accent} />
              <Txt muted style={{ fontSize: 13 }}>
                Ciborgue pensando…
              </Txt>
            </View>
          )}
        </ScrollView>

        <View
          style={[
            styles.composerContainer,
            {
              borderTopColor: c.line,
              paddingBottom: navMode === 'dock' ? (keyboardVisible ? 8 : insets.bottom + 80) : Math.max(12, insets.bottom + 8),
            },
          ]}>
          <ScrollView
            horizontal
            showsHorizontalScrollIndicator={false}
            keyboardShouldPersistTaps="handled"
            accessibilityLabel="Sugestões de perguntas rápidas"
            contentContainerStyle={styles.chipsRow}>
            {quick.map(message => (
              <Pressable
                key={message}
                accessibilityRole="button"
                accessibilityLabel={message}
                accessibilityState={{ disabled: sending }}
                disabled={sending}
                onPress={() => {
                  setText(message);
                  void Haptics.selectionAsync?.().catch(() => {});
                }}
                style={({ pressed }) => [
                  styles.chip,
                  {
                    borderColor: c.line,
                    backgroundColor: c.surface,
                    opacity: sending ? 0.5 : pressed ? 0.72 : 1,
                  },
                ]}>
                <Ionicons name="sparkles-outline" size={14} color={c.accent} />
                <Txt style={{ fontSize: 13, color: c.text }}>{message}</Txt>
              </Pressable>
            ))}
          </ScrollView>

          <View style={styles.composerRow}>
            <TextInput
              accessibilityLabel="Mensagem"
              placeholder="Digite uma mensagem..."
              placeholderTextColor={c.muted}
              value={text}
              onChangeText={setText}
              editable={!sending}
              multiline
              maxLength={800}
              autoCorrect={false}
              underlineColorAndroid="transparent"
              selectionColor={c.accent}
              onFocus={() => setFocused(true)}
              onBlur={() => setFocused(false)}
              style={[
                styles.input,
                {
                  color: c.text,
                  backgroundColor: c.surface,
                  borderColor: focused ? c.accent : c.line,
                  maxHeight: isShortHeight ? 64 : 120,
                  opacity: sending ? 0.58 : 1,
                },
              ]}
            />
            <Action
              title="Enviar"
              icon="send-outline"
              active
              disabled={disabled || !text.trim()}
              pending={sending}
              onPress={submit}
            />
          </View>
        </View>
      </KeyboardAvoidingView>
    </Screen>
  );
}

const styles = StyleSheet.create({
  flex: { flex: 1 },
  clearBtn: {
    width: TOUCH_TARGET,
    height: TOUCH_TARGET,
    borderRadius: 14,
    alignItems: 'center',
    justifyContent: 'center',
  },
  timeline: { paddingVertical: 12, gap: 10 },
  emptyTimeline: { flexGrow: 1, justifyContent: 'center' },
  emptyBox: {
    alignSelf: 'center',
    width: '100%',
    maxWidth: 420,
    padding: 20,
    borderRadius: 16,
    borderWidth: StyleSheet.hairlineWidth,
    alignItems: 'center',
    gap: 8,
  },
  emptyText: { textAlign: 'center' },
  bubble: {
    paddingHorizontal: 14,
    paddingVertical: 11,
    borderRadius: 16,
  },
  proposalCard: { padding: 14, borderRadius: 14, gap: 8 },
  thinking: { flexDirection: 'row', alignItems: 'center', gap: 8, paddingVertical: 6 },
  composerContainer: {
    borderTopWidth: StyleSheet.hairlineWidth,
    paddingTop: 10,
    gap: 8,
  },
  chipsRow: { gap: 8, paddingVertical: 2 },
  chip: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: 6,
    minHeight: 40,
    paddingHorizontal: 12,
    paddingVertical: 8,
    borderRadius: 20,
    borderWidth: 1,
  },
  composerRow: {
    flexDirection: 'row',
    alignItems: 'flex-end',
    gap: 8,
  },
  input: {
    flex: 1,
    minHeight: TOUCH_TARGET,
    paddingHorizontal: 14,
    paddingVertical: 12,
    borderWidth: 1,
    borderRadius: 14,
    fontSize: 16,
  },
});
