import { useRouter } from 'expo-router';
import { useState } from 'react';
import { StyleSheet, View } from 'react-native';
import { ApiError, cameraSlugId, cameraStatus, httpUrl, integer, type Body } from '../api/protocol';
import { useConfirm } from '../components/feedback-context';
import { Sheet } from '../components/sheet';
import {
  Action,
  BalancedColumns,
  Card,
  Field,
  Grid,
  Notice,
  Row,
  Screen,
  Selection,
  Skeleton,
  Toggle,
  Txt,
  useAction,
  useDisabled,
  usePalette,
} from '../components/ui';
import { useResource } from '../hooks/use-resource';
import { useResponsive } from '../hooks/use-responsive';
import { mutate, refresh, useConnectionValue, useRobot } from '../stores/robot';

const patrolPresets = [10, 20, 30, 60];

export default function CamerasScreen() {
  const router = useRouter();
  const c = usePalette();
  const confirm = useConfirm('danger');
  const { isCompact, isLargeFont, gap } = useResponsive();
  const cams = useResource('cameras', cameraStatus);
  const busy = useConnectionValue(s => s.busy);
  const disabled = useDisabled();
  const a = useAction();
  const form = useAction();
  const statusData = useRobot(s => s);
  const canUpsert = statusData?.capabilities?.cameraUpsert === true;

  const [intervalDraft, setIntervalDraft] = useState<string>();
  const [showAdd, setShowAdd] = useState(false);
  const [camName, setCamName] = useState('');
  const [camUrl, setCamUrl] = useState('');
  const [camSentinel, setCamSentinel] = useState(false);

  const v = cams.value;
  const intervalValue = intervalDraft ?? String(v?.patrolIntervalS ?? 10);
  const inlineRows = !isCompact && !isLargeFont;

  async function cameraAction(body: Body) {
    const next = await mutate('cameras', body, cameraStatus);
    cams.setValue(next);
    await refresh();
    return next;
  }

  function applyPatrol(enabled: boolean, rawInterval = intervalValue) {
    void a.run(async () => {
      const interval_s = integer(rawInterval, 5, 120, 'Intervalo da ronda');
      await cameraAction({ action: 'patrol', enabled, interval_s });
      setIntervalDraft(undefined);
      return enabled ? `Ronda automática ativa (${interval_s}s).` : 'Ronda automática desativada.';
    });
  }

  function saveNewCamera() {
    void form.run(async () => {
      const name = camName.trim();
      if (!name) throw new ApiError('Informe um nome para a câmera.');
      const snapshot_url = httpUrl(camUrl, 'URL HTTP JPEG');
      const baseId = cameraSlugId(name);
      const exists = v?.cameras.some(item => item.id === baseId) ?? false;
      const id = exists ? `${baseId.slice(0, 20)}-${Date.now().toString(36).slice(-3)}` : baseId;
      await cameraAction({
        action: 'upsert',
        id,
        name,
        snapshot_url,
        mode: 'DIRECT',
        sentinel: camSentinel,
      });
      setCamName('');
      setCamUrl('');
      setCamSentinel(false);
      setShowAdd(false);
      return `Câmera "${name}" salva no ESP32.`;
    });
  }

  return (
    <Screen
      title="Câmeras"
      icon="videocam-outline"
      onBack={() => router.navigate('/')}
      backLabel="Voltar ao início"
      onRefresh={cams.reload}>
      <Notice text={a.notice} failed={a.failed} />
      <BalancedColumns columns={isCompact ? 1 : 2} gap={gap}>
        <Card title="Visor 296×240 (Olho Mágico)">
          <Txt style={{ fontWeight: '800' }}>
            {v?.viewing ? `Exibindo: ${v.activeName || v.activeId} (${v.activeBadge})` : 'Visor inativo'}
          </Txt>
          <Txt muted>
            {v ? `${v.count}/4 perfis sincronizados no robô` : 'Aguardando leitura das câmeras do ESP32.'}
          </Txt>
          <Grid minCell={130} maxColumns={2} gap={8}>
            <Action
              fill
              title="Parar visor"
              icon="stop-circle-outline"
              disabled={disabled || !v?.viewing}
              onPress={() =>
                void a.run(() => cameraAction({ action: 'stop' }), 'Visor da câmera encerrado.')
              }
            />
            {canUpsert && (
              <Action
                fill
                title="Nova câmera HTTP"
                icon="add-outline"
                active
                disabled={disabled}
                onPress={() => setShowAdd(true)}
              />
            )}
          </Grid>
          {statusData && !canUpsert && (
            <Txt muted>
              Cadastro direto no celular requer atualização do firmware; você ainda pode controlar câmeras enviadas pela Bancada PC.
            </Txt>
          )}
        </Card>

        <Card title="Sentinela e Ronda Automática">
          <Toggle
            label="Modo Sentinela"
            value={v?.sentinelEnabled ?? statusData?.camSentinel ?? false}
            disabled={disabled}
            onChange={enabled =>
              void a.run(
                () => cameraAction({ action: 'sentinel', enabled }),
                enabled ? 'Sentinela ativado.' : 'Sentinela desativado.',
              )
            }
          />
          <Toggle
            label="Ronda Automática"
            value={v?.patrolEnabled ?? statusData?.camPatrol ?? false}
            disabled={disabled || !(v?.count ?? 0)}
            onChange={enabled => applyPatrol(enabled)}
          />
          <Txt muted>Intervalo da ronda (5 a 120s)</Txt>
          <Grid minCell={68} maxColumns={4} gap={8}>
            {patrolPresets.map(seconds => (
              <Selection
                key={seconds}
                fill
                centered
                label={`${seconds}s`}
                kind="radio"
                checked={intervalValue === String(seconds)}
                onPress={() => setIntervalDraft(String(seconds))}
              />
            ))}
          </Grid>
          <Field
            label="Intervalo personalizado (segundos)"
            value={intervalValue}
            onChangeText={setIntervalDraft}
            keyboardType="number-pad"
            maxLength={3}
          />
          <Action
            title="Aplicar intervalo"
            disabled={disabled}
            onPress={() => applyPatrol(v?.patrolEnabled ?? statusData?.camPatrol ?? false)}
          />
        </Card>

        <Card title="Câmeras sincronizadas">
          {cams.pending && !v && <Skeleton />}
          <Notice text={cams.error} failed />
          {v && v.cameras.length === 0 && (
            <Txt muted>
              Nenhuma câmera sincronizada. Envie câmeras pela Bancada no PC (incluindo RTSP) ou cadastre uma câmera HTTP JPEG direta.
            </Txt>
          )}
          {v?.cameras.map(item => {
            const activeHere = v.viewing && v.activeId === item.id;
            return (
              <View
                key={item.id}
                style={[
                  styles.itemRow,
                  { borderTopColor: c.line },
                  inlineRows ? styles.itemInline : styles.itemStacked,
                ]}>
                <View style={inlineRows ? styles.itemInfo : undefined}>
                  <Txt style={{ fontWeight: '800' }}>{item.name}</Txt>
                  <Txt muted>
                    Modo {item.mode}
                    {item.sentinel ? ' · Sentinela' : ''}
                    {activeHere ? ' · No visor' : ''}
                  </Txt>
                </View>
                {inlineRows ? (
                  <Row>
                    <Action
                      title={activeHere ? 'Reabrir' : 'Ver no visor'}
                      icon="eye-outline"
                      active={activeHere}
                      disabled={disabled || !item.hasUrl}
                      onPress={() =>
                        void a.run(
                          () => cameraAction({ action: 'view', id: item.id }),
                          `Exibindo "${item.name}" no visor 296×240.`,
                        )
                      }
                    />
                    {canUpsert && (
                      <Action
                        title="Remover"
                        variant="danger"
                        disabled={disabled}
                        onPress={() =>
                          confirm('Remover câmera', `Remover "${item.name}" da lista do Ciborgue?`, () =>
                            void a.run(
                              () => cameraAction({ action: 'remove', id: item.id }),
                              `Câmera "${item.name}" removida.`,
                            ),
                          )
                        }
                      />
                    )}
                  </Row>
                ) : (
                  <Grid minCell={120} maxColumns={canUpsert ? 2 : 1} gap={8}>
                    <Action
                      fill
                      title={activeHere ? 'Reabrir' : 'Ver no visor'}
                      icon="eye-outline"
                      active={activeHere}
                      disabled={disabled || !item.hasUrl}
                      onPress={() =>
                        void a.run(
                          () => cameraAction({ action: 'view', id: item.id }),
                          `Exibindo "${item.name}" no visor 296×240.`,
                        )
                      }
                    />
                    {canUpsert && (
                      <Action
                        fill
                        title="Remover"
                        variant="danger"
                        disabled={disabled}
                        onPress={() =>
                          confirm('Remover câmera', `Remover "${item.name}" da lista do Ciborgue?`, () =>
                            void a.run(
                              () => cameraAction({ action: 'remove', id: item.id }),
                              `Câmera "${item.name}" removida.`,
                            ),
                          )
                        }
                      />
                    )}
                  </Grid>
                )}
              </View>
            );
          })}
        </Card>
      </BalancedColumns>

      {showAdd && (
        <Sheet
          title="Nova câmera HTTP JPEG"
          presentation="dialog"
          busy={busy || form.pending}
          onClose={() => setShowAdd(false)}>
          <Field
            label="Nome da câmera"
            value={camName}
            onChangeText={setCamName}
            maxLength={40}
            placeholder="Ex: Garagem ESP-CAM"
          />
          <Field
            label="URL HTTP JPEG"
            value={camUrl}
            onChangeText={setCamUrl}
            autoCapitalize="none"
            keyboardType="url"
            placeholder="http://192.168.1.50/snapshot.jpg"
          />
          <Toggle label="Monitorar no Sentinela" value={camSentinel} onChange={setCamSentinel} />
          <Txt muted>
            Câmeras RTSP continuam usando a Bridge da Bancada no PC; aqui você adiciona fontes HTTP JPEG diretas sem apagar as da Bancada.
          </Txt>
          <Notice text={form.notice} failed={form.failed} />
          <Action
            title="Salvar câmera"
            icon="save-outline"
            active
            disabled={disabled || !camName.trim() || !camUrl.trim()}
            pending={form.pending}
            onPress={saveNewCamera}
          />
        </Sheet>
      )}
    </Screen>
  );
}

const styles = StyleSheet.create({
  itemRow: { borderTopWidth: StyleSheet.hairlineWidth, paddingTop: 10 },
  itemStacked: { gap: 8, paddingVertical: 4 },
  itemInline: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', gap: 12 },
  itemInfo: { flex: 1, gap: 2 },
});
