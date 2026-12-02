import { Linking, Platform, StyleSheet, View, type StyleProp, type ViewStyle } from 'react-native';
import { checkNow, setAutoCheck, startApkUpdate, useUpdater } from '../stores/updater';
import { useConfirm } from './feedback-context';
import { Action, Card, Grid, Notice, Toggle, Txt, usePalette } from './ui';

export function UpdateCard({ style }: { style?: StyleProp<ViewStyle> }) {
  const c = usePalette();
  const confirm = useConfirm();
  const updater = useUpdater();
  const { status, currentVersion, latest, progress, message, error, autoCheck } = updater;

  const busy = status === 'checking' || status === 'downloading' || status === 'verifying';
  const hasUpdate = Boolean(
    latest && (status === 'available' || status === 'downloading' || status === 'verifying' || status === 'ready'),
  );
  const canInstallApk = Boolean(Platform.OS === 'android' && latest?.apk?.sha256);

  return (
    <Card title="Atualizações" style={style}>
      <Txt>Versão atual · v{currentVersion}</Txt>
      <Toggle
        label="Verificar atualizações automaticamente"
        value={autoCheck}
        disabled={busy}
        onChange={next => void setAutoCheck(next)}
      />

      {hasUpdate && latest && (
        <View style={[styles.releaseBox, { backgroundColor: c.tint, borderColor: c.accent }]}>
          <Txt style={{ fontWeight: '800' }}>Nova versão disponível · v{latest.version}</Txt>
          {!!latest.notes && (
            <Txt muted numberOfLines={4} style={styles.notes}>
              {latest.notes}
            </Txt>
          )}
          <Txt muted style={styles.checksumText}>
            {latest.apk?.sha256
              ? `Integridade SHA-256 verificável (${latest.apk.sha256.slice(0, 12)}…)`
              : 'Release sem checksum SHA-256 publicado — baixe manualmente pelo GitHub.'}
          </Txt>

          {(status === 'downloading' || status === 'verifying') && (
            <View style={styles.progressWrap}>
              <View style={[styles.progressTrack, { backgroundColor: c.track }]}>
                <View
                  style={[
                    styles.progressFill,
                    { backgroundColor: c.accent, width: `${Math.round(progress * 100)}%` },
                  ]}
                />
              </View>
              <Txt muted style={styles.progressLabel}>
                {status === 'verifying' ? 'Validando SHA-256…' : `${Math.round(progress * 100)}%`}
              </Txt>
            </View>
          )}

          <Grid minCell={130} maxColumns={canInstallApk ? 2 : 1} gap={8}>
            {canInstallApk && (
              <Action
                fill
                active
                icon="download-outline"
                title={status === 'ready' ? 'Instalar APK' : 'Baixar e instalar'}
                pending={status === 'downloading' || status === 'verifying'}
                disabled={status === 'checking'}
                onPress={() =>
                  confirm(
                    'Instalar atualização',
                    `Baixar a versão v${latest.version} do GitHub oficial, validar o checksum SHA-256 e abrir o instalador do Android?`,
                    () => void startApkUpdate(),
                  )
                }
              />
            )}
            <Action
              fill
              icon="open-outline"
              title="Ver no GitHub"
              disabled={status === 'downloading' || status === 'verifying'}
              onPress={() => void Linking.openURL(latest.htmlUrl)}
            />
          </Grid>
        </View>
      )}

      {!!error && <Notice failed text={error} />}
      {!error && !!message && !hasUpdate && <Notice text={message} />}

      <Action
        fill
        icon="refresh-outline"
        title={status === 'checking' ? 'Verificando…' : 'Verificar agora'}
        pending={status === 'checking'}
        disabled={status === 'downloading' || status === 'verifying'}
        onPress={() => void checkNow()}
      />
    </Card>
  );
}

const styles = StyleSheet.create({
  releaseBox: {
    padding: 12,
    borderRadius: 12,
    borderWidth: StyleSheet.hairlineWidth,
    gap: 8,
  },
  notes: { fontSize: 13, lineHeight: 18 },
  checksumText: { fontSize: 12, lineHeight: 16 },
  progressWrap: { gap: 4 },
  progressTrack: { height: 6, borderRadius: 3, overflow: 'hidden' },
  progressFill: { height: '100%', borderRadius: 3 },
  progressLabel: { fontSize: 12, lineHeight: 16 },
});
