import { useRouter } from 'expo-router';
import { useState } from 'react';
import { StyleSheet, View } from 'react-native';
import { meshActionResult, meshState, type Body } from '../api/protocol';
import {
  Action,
  BalancedColumns,
  Card,
  Choices,
  Field,
  Grid,
  Notice,
  Screen,
  Selection,
  Skeleton,
  Txt,
  useAction,
  useDisabled,
  usePalette,
} from '../components/ui';
import { emotions, meshChoreoModes, meshQuickEmotions, states } from '../constants/robot';
import { useResource } from '../hooks/use-resource';
import { useResponsive } from '../hooks/use-responsive';
import { mutate, refresh, useRobot } from '../stores/robot';
import { label, metric } from '../utils/format';

const dialogTurnOptions = { '2': '2 turnos', '3': '3 turnos', '4': '4 turnos' } as const;

export default function MeshScreen() {
  const router = useRouter();
  const c = usePalette();
  const { isCompact, isWideExpanded, gap } = useResponsive();
  const mesh = useResource('mesh', meshState);
  const disabled = useDisabled();
  const a = useAction();
  const s = useRobot(state => state);

  const [target, setTarget] = useState('*');
  const [intercomMsg, setIntercomMsg] = useState('');
  const [alertSummary, setAlertSummary] = useState('');
  const [dialogTopic, setDialogTopic] = useState('como está o dia hoje');
  const [dialogTurns, setDialogTurns] = useState<keyof typeof dialogTurnOptions>('2');

  const peers = mesh.value?.peers ?? [];
  const activeTarget = target === '*' || peers.some(p => p.id === target) ? target : '*';
  const devName = mesh.value?.deviceName || s?.deviceName || 'Ciborgue';
  const devRoom = mesh.value?.deviceRoom || s?.deviceRoom || 'LAN';
  const devId = mesh.value?.deviceId || s?.deviceId || '—';

  async function meshAction(body: Body) {
    const res = await mutate('mesh', body, meshActionResult, 12000);
    mesh.setValue({
      deviceId: devId === '—' ? '' : devId,
      deviceName: devName,
      deviceRoom: devRoom,
      peers: res.peers,
    });
    void refresh();
    return res.message || 'Comando Multi-Ciborgue enviado.';
  }

  return (
    <Screen
      title="Multi-Ciborgue"
      icon="git-network-outline"
      onBack={() => router.navigate('/')}
      backLabel="Voltar ao início"
      onRefresh={mesh.reload}>
      <Notice text={a.notice} failed={a.failed} />
      <BalancedColumns columns={isCompact ? 1 : 2} gap={gap}>
        <Card title="Rede LAN & Colegas">
          <Txt style={{ fontWeight: '800' }}>
            {devName} · {devRoom}
          </Txt>
          <Txt muted>ID {devId}</Txt>
          <Grid minCell={130} maxColumns={2} gap={8}>
            <Action
              fill
              title="Buscar colegas"
              icon="search-outline"
              active
              disabled={disabled}
              pending={a.pending}
              onPress={() => void a.run(() => meshAction({ action: 'discover' }))}
            />
            <Action
              fill
              title="Identidade e chave"
              icon="key-outline"
              onPress={() => router.navigate('/configuracoes')}
            />
          </Grid>
          {mesh.pending && !mesh.value && <Skeleton />}
          <Notice text={mesh.error} failed />
          <View accessibilityRole="radiogroup" accessibilityLabel="Alvo na rede LAN" style={{ gap: 8 }}>
            <Selection
              label={`Todos na LAN (${peers.length} colega${peers.length === 1 ? '' : 's'})`}
              kind="radio"
              checked={activeTarget === '*'}
              onPress={() => setTarget('*')}
            />
            {peers.map(peer => (
              <View key={peer.id} style={[styles.peerRow, { borderTopColor: c.line }]}>
                <Selection
                  label={`${peer.name} (${peer.room})`}
                  kind="radio"
                  checked={activeTarget === peer.id}
                  onPress={() => setTarget(peer.id)}
                />
                <Txt muted style={styles.peerMeta}>
                  {peer.ip || 'Sem IP'} · {label(states, peer.state)} · {label(emotions, peer.emotion)} ·{' '}
                  {metric(peer.rssi, ' dBm')}
                </Txt>
              </View>
            ))}
          </View>
          {mesh.value && peers.length === 0 && (
            <Txt muted>Nenhum colega descoberto agora. Confirme que os robôs usam a mesma rede e chave LAN.</Txt>
          )}
        </Card>

        <Card title="Intercomunicador">
          <Field
            label="Recado para exibir e falar no alvo"
            value={intercomMsg}
            onChangeText={setIntercomMsg}
            maxLength={160}
            placeholder="Ex: Café pronto na cozinha!"
          />
          <Action
            title="Enviar recado"
            icon="megaphone-outline"
            active
            disabled={disabled || !intercomMsg.trim()}
            onPress={() =>
              void a.run(async () => {
                const msg = await meshAction({
                  action: 'intercom',
                  target: activeTarget,
                  message: intercomMsg.trim(),
                });
                setIntercomMsg('');
                return msg;
              })
            }
          />
        </Card>

        <Card title="Contágio Emocional & Coreografias">
          <Txt muted>Contágio de expressão</Txt>
          <Grid minCell={110} maxColumns={isWideExpanded ? 3 : 2} gap={8}>
            {Object.entries(meshQuickEmotions).map(([emoKey, title]) => (
              <Action
                key={emoKey}
                fill
                title={title}
                disabled={disabled}
                onPress={() =>
                  void a.run(() =>
                    meshAction({ action: 'emotion', target: activeTarget, emotion: emoKey }),
                  )
                }
              />
            ))}
          </Grid>
          <Txt muted>Coreografias em grupo</Txt>
          <Grid minCell={135} maxColumns={isWideExpanded ? 3 : 2} gap={8}>
            {Object.entries(meshChoreoModes).map(([modeKey, title]) => (
              <Action
                key={modeKey}
                fill
                title={title}
                icon="sparkles-outline"
                disabled={disabled}
                onPress={() =>
                  void a.run(() =>
                    meshAction({ action: 'choreo', target: activeTarget, mode: modeKey }),
                  )
                }
              />
            ))}
          </Grid>
        </Card>

        <Card title="Squad Sync & Diálogo IA">
          <Txt muted>Rotinas sincronizadas</Txt>
          <Grid minCell={140} maxColumns={2} gap={8}>
            <Action
              fill
              title="Pomodoro Squad 25/5"
              icon="timer-outline"
              disabled={disabled}
              onPress={() =>
                void a.run(() =>
                  meshAction({
                    action: 'squad_sync',
                    target: activeTarget,
                    kind: 'pomo_start',
                    focus: 25,
                    break: 5,
                  }),
                )
              }
            />
            <Action
              fill
              title="Silenciar alarmes"
              icon="notifications-off-outline"
              disabled={disabled}
              onPress={() =>
                void a.run(() =>
                  meshAction({ action: 'squad_sync', target: activeTarget, kind: 'alarm_stop' }),
                )
              }
            />
          </Grid>
          <Field
            label="Alerta LAN (opcional)"
            value={alertSummary}
            onChangeText={setAlertSummary}
            maxLength={120}
            placeholder="Movimento detectado na entrada"
          />
          <Action
            title="Enviar alerta LAN"
            icon="alert-circle-outline"
            disabled={disabled}
            onPress={() =>
              void a.run(async () => {
                const msg = await meshAction({
                  action: 'squad_sync',
                  target: activeTarget,
                  kind: 'cam_alert',
                  summary: alertSummary.trim() || 'Alerta de rede LAN',
                });
                setAlertSummary('');
                return msg;
              })
            }
          />
          <View style={[styles.divider, { borderTopColor: c.line }]} />
          <Field
            label="Tema do diálogo entre Ciborgues"
            value={dialogTopic}
            onChangeText={setDialogTopic}
            maxLength={120}
          />
          <Choices<keyof typeof dialogTurnOptions>
            grid
            minCell={95}
            maxColumns={3}
            items={dialogTurnOptions}
            selected={dialogTurns}
            onSelect={setDialogTurns}
          />
          <Action
            title="Iniciar diálogo"
            icon="chatbubbles-outline"
            active
            disabled={disabled || !dialogTopic.trim()}
            onPress={() =>
              void a.run(() =>
                meshAction({
                  action: 'dialog',
                  target: activeTarget,
                  topic: dialogTopic.trim(),
                  max_turns: Number(dialogTurns),
                }),
              )
            }
          />
        </Card>
      </BalancedColumns>
    </Screen>
  );
}

const styles = StyleSheet.create({
  peerRow: { borderTopWidth: StyleSheet.hairlineWidth, paddingTop: 8, gap: 4 },
  peerMeta: { fontSize: 12, lineHeight: 16, paddingLeft: 4 },
  divider: { borderTopWidth: StyleSheet.hairlineWidth, marginVertical: 4 },
});
