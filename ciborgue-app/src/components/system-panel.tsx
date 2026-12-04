import { StyleSheet, View } from 'react-native';
import { ack, personality, type Status } from '../api/protocol';
import { mutate } from '../stores/robot';
import { duration, label, metric } from '../utils/format';
import { useConfirm } from './feedback-context';
import { Action, Grid, Notice, Txt, usePalette } from './ui';

type Personality = ReturnType<typeof personality>;

export const powerStages = { AWAKE: 'Acordado', ECO: 'Eco', LIGHT_SLEEP: 'Sono leve' };

interface SystemPanelProps {
  statusData: Status | undefined;
  personalityValue: Personality | undefined;
  personalityError: string;
  onPersonalityUpdate: (next: Personality) => void;
  disabled: boolean;
  action: {
    notice: string;
    failed: boolean;
    run: (job: () => Promise<unknown>, success?: string) => Promise<void>;
  };
}

export function SystemPanel({
  statusData: s,
  personalityValue,
  personalityError,
  onPersonalityUpdate,
  disabled,
  action: a,
}: SystemPanelProps) {
  const confirm = useConfirm();
  return (
    <>
      <SystemReadings
        title="Rede"
        readings={[
          ['Wi-Fi', s?.ssid || '—'],
          ['IP', s?.ip || '—'],
          ['Sinal', s?.wifi ? metric(s.rssi, ' dBm') : '—'],
          ['Portal', s ? (s.portal ? 'Aberto' : 'Fechado') : '—'],
          ['Modo de rede', s?.network ?? '—'],
          ['Identidade', s?.deviceName ? `${s.deviceName} (${s.deviceRoom || 'LAN'})` : '—'],
          ['Colegas LAN', metric(s?.meshPeers ?? NaN)],
          ['Bluetooth', s?.bleEnabled == null ? '—' : s.bleEnabled ? 'Ativo' : 'Desativado'],
        ]}
      />
      <SystemReadings
        title="Dispositivo"
        readings={[
          ['Modo de energia', s ? label(powerStages, s.power) : '—'],
          ['Temperatura', metric(s?.temp ?? NaN, ' °C')],
          ['Ligado há', duration(s?.uptime ?? NaN)],
          ['Heap livre', metric(s?.heap ?? NaN, ' KB')],
          ['PSRAM livre', metric(s?.psram ?? NaN, ' KB')],
          ['Câmera no visor', s ? (s.camActive ? s.camId || 'Ativa' : 'Inativa') : '—'],
        ]}
      />
      <SystemReadings
        title="Personalidade"
        readings={[
          ['Humor', s?.moodLabel ?? personalityValue?.label ?? '—'],
          ['Energia', metric(s?.energy ?? NaN, '%')],
          ['Carinhos', metric(personalityValue?.pets ?? NaN)],
          ['Conversas', metric(personalityValue?.chats ?? NaN)],
        ]}
      />
      <Notice text={personalityError} failed />
      <Notice text={a.notice} failed={a.failed} />
      <Txt style={styles.sectionTitle}>Ações</Txt>
      <Grid minCell={130} maxColumns={3}>
        <Action title="Acordar" fill disabled={disabled} onPress={() => void a.run(() => mutate('sleep', { mode: 'wake' }, ack))} />
        <Action title="Eco" fill disabled={disabled} onPress={() => void a.run(() => mutate('sleep', { mode: 'eco' }, ack))} />
        <Action
          title="Dormir"
          fill
          disabled={disabled}
          onPress={() =>
            confirm('Sono leve', 'O robô pode precisar de toque ou botão para acordar.', () =>
              void a.run(() => mutate('sleep', { mode: 'light' }, ack)),
            )
          }
        />
        <Action
          title="Abrir portal"
          fill
          disabled={disabled || s?.portal}
          onPress={() => void a.run(() => mutate('portal', { action: 'start' }, ack))}
        />
        <Action
          title="Mostrar humor"
          fill
          disabled={disabled}
          onPress={() => void a.run(async () => onPersonalityUpdate(await mutate('personality', {}, personality)))}
        />
      </Grid>
    </>
  );
}

function SystemReadings({ title, readings }: { title: string; readings: [string, string][] }) {
  const c = usePalette();
  return (
    <View style={{ gap: 8 }}>
      <Txt style={styles.sectionTitle}>{title}</Txt>
      <Grid minCell={125} maxColumns={3}>
        {readings.map(([name, value]) => (
          <View key={name} style={[styles.readingCell, { backgroundColor: c.bg }]}>
            <Txt muted style={styles.small}>
              {name}
            </Txt>
            <Txt style={{ fontWeight: '800' }}>{value}</Txt>
          </View>
        ))}
      </Grid>
    </View>
  );
}

const styles = StyleSheet.create({
  small: { fontSize: 13, lineHeight: 18 },
  readingCell: { flex: 1, padding: 10, borderRadius: 12, minHeight: 60, gap: 3 },
  sectionTitle: { fontWeight: '800' },
});
