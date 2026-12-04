import { Ionicons } from '@expo/vector-icons';
import * as Haptics from 'expo-haptics';
import { useRouter } from 'expo-router';
import { useEffect, useState } from 'react';
import { AccessibilityInfo, Animated, Pressable, StyleSheet, View } from 'react-native';
import { cameraStatus, personality } from '../api/protocol';
import { Countdown } from '../components/countdown';
import { AudioControls, ExpressionControls, LedControls } from '../components/robot-controls';
import { Sheet } from '../components/sheet';
import { SystemPanel, powerStages } from '../components/system-panel';
import { Action, Card, Choices, Grid, Notice, Screen, Toggle, Txt, useAction, useDisabled, usePalette, type IconName } from '../components/ui';
import { emotions, pomoPhases, states } from '../constants/robot';
import { useResource } from '../hooks/use-resource';
import { useResponsive } from '../hooks/use-responsive';
import { mutate, send, useConnectionValue, useTelemetry } from '../stores/robot';
import { label, metric, rgb } from '../utils/format';

type Panel = 'Expressões' | 'LED' | 'Áudio' | 'Sistema';
const panelChoices: Record<Panel, Panel> = {
  Expressões: 'Expressões',
  LED: 'LED',
  Áudio: 'Áudio',
  Sistema: 'Sistema',
};

export default function Dashboard() {
  const router = useRouter();
  const c = usePalette();
  const { useSplitView, isExtraNarrow, isMedium, isLargeFont, gap } = useResponsive();
  const snapshot = useTelemetry();
  const online = useConnectionValue(s => s.online);
  const busy = useConnectionValue(s => s.busy);
  const disabled = useDisabled();
  const a = useAction();
  const p = useResource('personality', personality);
  const [panel, setPanel] = useState<Panel>();
  const s = snapshot?.data;
  const activeSplitPanel: Panel = panel ?? 'Expressões';

  const leftColumn = (
    <View style={useSplitView ? [styles.splitMaster, { gap }] : { gap }}>
      <View
        accessibilityRole="summary"
        accessibilityLabel={`Telemetria do robô: Estado ${s ? label(states, s.state) : 'indisponível'}, Emoção ${s ? label(emotions, s.emotion) : 'indisponível'}, Afeto ${metric(s?.affection ?? NaN, '%')}`}
        style={[
          styles.telemetry,
          { backgroundColor: c.surface, borderColor: c.line, padding: isExtraNarrow ? 12 : 14 },
        ]}>
        <Reading title="Estado" value={s ? label(states, s.state) : '—'} wrapCell={isExtraNarrow || isLargeFont} />
        <Reading title="Emoção" value={s ? label(emotions, s.emotion) : '—'} wrapCell={isExtraNarrow || isLargeFont} />
        <Reading title="Afeto" value={metric(s?.affection ?? NaN, '%')} wrapCell={isExtraNarrow || isLargeFont} />
      </View>

      <Grid minCell={isExtraNarrow ? 120 : 138} maxColumns={useSplitView ? 2 : isMedium ? 4 : 2} gap={gap}>
        <Shortcut
          icon="heart-outline"
          title="Carinho"
          detail="Enviar agora"
          disabled={disabled}
          onPress={() => {
            void Haptics.impactAsync?.(Haptics.ImpactFeedbackStyle.Medium).catch(() => {});
            void a.run(() => send('pet'), 'Carinho enviado.');
          }}
        />
        <Shortcut
          icon="happy-outline"
          title="Expressões"
          detail="Rosto e estado"
          selected={useSplitView && activeSplitPanel === 'Expressões'}
          onPress={() => setPanel('Expressões')}
        />
        <Shortcut
          icon="color-palette-outline"
          title="LED"
          detail={s ? 'Cor e efeitos' : 'Sem leitura'}
          color={s && rgb(s.rgb)}
          selected={useSplitView && activeSplitPanel === 'LED'}
          onPress={() => setPanel('LED')}
        />
        <Shortcut
          icon="volume-medium-outline"
          title="Áudio"
          detail={s ? (s.mute ? 'Mudo' : `Volume ${s.volume}%`) : 'Volume e sons'}
          selected={useSplitView && activeSplitPanel === 'Áudio'}
          onPress={() => setPanel('Áudio')}
        />
        <Shortcut
          icon="videocam-outline"
          title="Câmeras"
          detail={s ? (s.camActive ? 'Visor ativo' : s.camPatrol ? 'Ronda ativa' : 'Olho Mágico') : 'Olho Mágico'}
          onPress={() => router.navigate('/cameras')}
        />
        <Shortcut
          icon="git-network-outline"
          title="Multi-Ciborgue"
          detail={s ? `${s.meshPeers ?? 0} colega(s) LAN` : 'Rede LAN'}
          onPress={() => router.navigate('/rede')}
        />
      </Grid>

      <Notice text={a.notice} failed={a.failed} />

      <Card title="Dispositivo">
        <Toggle
          label="Relógio de mesa"
          value={s?.clock ?? false}
          disabled={disabled}
          onChange={active => void a.run(() => send('desk_clock', { active }))}
        />
        <View style={styles.deviceLine}>
          <Txt muted>Energia · {s ? label(powerStages, s.power) : '—'}</Txt>
          <Action
            title="Sistema"
            icon="options-outline"
            active={useSplitView && activeSplitPanel === 'Sistema'}
            onPress={() => setPanel('Sistema')}
          />
        </View>
      </Card>

      {snapshot && s && (!!s.timerTotal || s.pomo || s.ringing || !!snapshot.timerFinished || s.camActive) && (
        <Card title="Atividade atual">
          {!!s.timerTotal && (
            <>
              <Txt>{s.timerLabel || 'Timer'}</Txt>
              <Countdown seconds={s.timer} receivedAt={snapshot.receivedAt} />
            </>
          )}
          {s.pomo && (
            <>
              <Txt>
                {s.pomoPhase === 'FOCUS' || s.pomoPhase === 'BREAK'
                  ? `${label(pomoPhases, s.pomoPhase)} · ${s.goal || 'Pomodoro'}`
                  : s.goal || 'Pomodoro'}
              </Txt>
              <Countdown seconds={s.pomoRemaining} receivedAt={snapshot.receivedAt} />
            </>
          )}
          {s.camActive && (
            <>
              <Txt>Câmera no visor · {s.camId || 'Ativa'}</Txt>
              <Grid minCell={125} maxColumns={2} gap={8}>
                <Action fill title="Abrir Câmeras" onPress={() => router.navigate('/cameras')} />
                <Action
                  fill
                  title="Parar câmera"
                  disabled={disabled}
                  onPress={() =>
                    void a.run(() => mutate('cameras', { action: 'stop' }, cameraStatus), 'Visor da câmera fechado.')
                  }
                />
              </Grid>
            </>
          )}
          {s.ringing && <Txt>Despertador tocando</Txt>}
          {!!snapshot.timerFinished && <Txt>Tempo encerrado · {snapshot.timerFinished}</Txt>}
          <Action title="Abrir Rotina" onPress={() => router.navigate('/tempo')} />
        </Card>
      )}
    </View>
  );

  const renderPanelContent = (currentPanel: Panel, pinnedFooter = false) => {
    if (currentPanel === 'Expressões') return <ExpressionControls pinnedFooter={pinnedFooter} />;
    if (currentPanel === 'LED') return <LedControls pinnedFooter={pinnedFooter} />;
    if (currentPanel === 'Áudio') return <AudioControls />;
    return (
      <SystemPanel
        statusData={s}
        personalityValue={p.value}
        personalityError={p.error}
        onPersonalityUpdate={p.setValue}
        disabled={disabled}
        action={a}
      />
    );
  };

  return (
    <Screen
      title="Ciborgue"
      icon="hardware-chip-outline"
      maxWidth={useSplitView ? 'full' : undefined}
      onRefresh={p.reload}
      onConnectionPress={() => router.navigate('/configuracoes')}>
      {useSplitView ? (
        <View style={styles.splitContainer}>
          {leftColumn}
          <View style={[styles.splitInspector, { backgroundColor: c.surface, borderColor: c.line }]}>
            <View style={styles.inspectorHeader}>
              <Txt style={styles.inspectorTitle}>{activeSplitPanel}</Txt>
              <Choices<Panel> items={panelChoices} selected={activeSplitPanel} onSelect={setPanel} />
            </View>
            {!online && (
              <Notice
                failed
                text={
                  activeSplitPanel === 'Sistema'
                    ? 'Ciborgue offline. Conecte o robô para usar as ações de sistema.'
                    : 'Ciborgue offline. Você pode continuar editando e enviar quando reconectar.'
                }
              />
            )}
            {renderPanelContent(activeSplitPanel)}
          </View>
        </View>
      ) : (
        leftColumn
      )}

      {!useSplitView && panel && (
        <Sheet
          title={panel}
          busy={busy}
          scrollable={panel !== 'Expressões' && panel !== 'LED'}
          onClose={() => setPanel(undefined)}
          offlineMessage={
            panel === 'Sistema' ? 'Ciborgue offline. Conecte o robô para usar as ações de sistema.' : undefined
          }>
          {renderPanelContent(panel, panel === 'Expressões' || panel === 'LED')}
        </Sheet>
      )}
    </Screen>
  );
}

function Reading({ title, value, wrapCell }: { title: string; value: string; wrapCell: boolean }) {
  return (
    <View style={[styles.readingItem, wrapCell ? styles.readingWrap : styles.readingRow]}>
      <Txt muted style={styles.small}>
        {title}
      </Txt>
      <Txt style={{ fontWeight: '800' }}>{value}</Txt>
    </View>
  );
}

function Shortcut({
  icon,
  title,
  detail,
  color,
  disabled,
  selected,
  onPress,
}: {
  icon: IconName;
  title: string;
  detail: string;
  color?: string;
  disabled?: boolean;
  selected?: boolean;
  onPress: () => void;
}) {
  const c = usePalette();
  const [scale] = useState(() => new Animated.Value(1));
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

  const animatePulse = () => {
    if (reduced) return;
    Animated.sequence([
      Animated.timing(scale, { toValue: 1.25, duration: 150, useNativeDriver: true }),
      Animated.timing(scale, { toValue: 1, duration: 150, useNativeDriver: true }),
    ]).start();
  };

  const handlePress = () => {
    animatePulse();
    onPress();
  };

  return (
    <Pressable
      accessibilityRole="button"
      accessibilityLabel={`${title}. ${detail}`}
      accessibilityState={{ disabled, selected }}
      disabled={disabled}
      onPress={handlePress}
      style={({ pressed }) => [
        styles.tile,
        {
          backgroundColor: selected ? c.tint : c.surface,
          borderColor: selected ? c.accent : c.line,
          borderWidth: selected ? 1.5 : StyleSheet.hairlineWidth,
          opacity: disabled || pressed ? 0.65 : 1,
        },
      ]}>
      <View style={styles.tileTop}>
        <Animated.View style={{ transform: [{ scale }] }}>
          <Ionicons name={icon} color={c.accent} size={24} />
        </Animated.View>
        {!!color && <View style={[styles.dot, { backgroundColor: color, borderWidth: 1, borderColor: c.line }]} />}
      </View>
      <Txt style={styles.tileTitle}>{title}</Txt>
      <Txt muted style={styles.small}>
        {detail}
      </Txt>
    </Pressable>
  );
}

const styles = StyleSheet.create({
  dot: { width: 10, height: 10, borderRadius: 5 },
  small: { fontSize: 13, lineHeight: 18 },
  telemetry: {
    flexDirection: 'row',
    flexWrap: 'wrap',
    gap: 12,
    borderRadius: 16,
    borderWidth: StyleSheet.hairlineWidth,
  },
  readingItem: { gap: 3, minWidth: 88 },
  readingRow: { flex: 1 },
  readingWrap: { flexGrow: 1, flexBasis: '44%' },
  deviceLine: { flexDirection: 'row', flexWrap: 'wrap', justifyContent: 'space-between', alignItems: 'center', gap: 10 },
  tile: { flex: 1, borderRadius: 16, padding: 15, minHeight: 102, gap: 4 },
  tileTop: { flexDirection: 'row', justifyContent: 'space-between', alignItems: 'center' },
  tileTitle: { fontSize: 17, lineHeight: 23, fontWeight: '800', marginTop: 4 },
  splitContainer: { flexDirection: 'row', alignItems: 'flex-start', gap: 20 },
  splitMaster: { flex: 5, minWidth: 300, maxWidth: 460 },
  splitInspector: {
    flex: 7,
    minWidth: 340,
    borderRadius: 18,
    borderWidth: StyleSheet.hairlineWidth,
    padding: 20,
    gap: 14,
  },
  inspectorHeader: { gap: 10 },
  inspectorTitle: { fontSize: 20, lineHeight: 26, fontWeight: '800' },
});
