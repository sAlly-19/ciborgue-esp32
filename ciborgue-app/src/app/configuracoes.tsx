import Constants from 'expo-constants';
import { useRouter } from 'expo-router';
import { useState } from 'react';
import { Linking, ScrollView, StyleSheet, View } from 'react-native';
import { ApiError } from '../api/protocol';
import { DisplayControls } from '../components/display-controls';
import { useConfirm } from '../components/feedback-context';
import { AudioControls } from '../components/robot-controls';
import { themes, useTheme } from '../components/theme';
import { Action, BalancedColumns, Card, Choices, Field, Grid, Notice, Screen, Selection, Toggle, Txt, useAction, useDisabled, usePalette } from '../components/ui';
import { UpdateCard } from '../components/update-card';
import { useResponsive } from '../hooks/use-responsive';
import { connect, send, useConnection, useRobot } from '../stores/robot';
import { metric } from '../utils/format';

export type SettingsCategory = 'todas' | 'rede' | 'dispositivo' | 'sistema';

const categories: Record<SettingsCategory, string> = {
  todas: 'Todas',
  rede: 'Rede',
  dispositivo: 'Dispositivo',
  sistema: 'Sistema',
};

export default function Settings() {
  const confirm = useConfirm();
  const router = useRouter();
  const c = usePalette();
  const { isCompact, isWideExpanded, isLargeFont, gap } = useResponsive();
  const { host, busy, ready } = useConnection();
  const s = useRobot(s => s);
  const disabled = useDisabled();
  const a = useAction();
  const [category, setCategory] = useState<SettingsCategory>('todas');
  const [address, setAddress] = useState<string>();
  const [city, setCity] = useState<string>();
  const theme = useTheme();
  const [ssid, setSsid] = useState('');
  const [password, setPassword] = useState('');
  const [key, setKey] = useState('');
  const [deviceName, setDeviceName] = useState<string>();
  const [deviceRoom, setDeviceRoom] = useState<string>();
  const [meshKey, setMeshKey] = useState('');

  function test(input: string) {
    void a.run(async () => {
      await connect(input);
      setAddress(undefined);
    }, 'Conexão confirmada e endereço salvo.');
  }

  const showNet = category === 'todas' || category === 'rede';
  const showDev = category === 'todas' || category === 'dispositivo';
  const showSys = category === 'todas' || category === 'sistema';
  const columnCount = isWideExpanded && category === 'todas' ? 3 : isCompact ? 1 : 2;
  const appVersion = Constants.expoConfig?.version ?? '1.0.0';

  return (
    <Screen title="Ajustes" icon="settings-outline">
      <Notice text={a.notice} failed={a.failed} />
      {isCompact || isLargeFont ? (
        <ScrollView horizontal showsHorizontalScrollIndicator={false} contentContainerStyle={styles.filterScroll}>
          <View accessibilityRole="radiogroup" style={styles.filterRow}>
            {(Object.keys(categories) as SettingsCategory[]).map(key => (
              <Selection
                key={key}
                label={categories[key]}
                kind="radio"
                checked={key === category}
                onPress={() => setCategory(key)}
              />
            ))}
          </View>
        </ScrollView>
      ) : (
        <Choices<SettingsCategory> items={categories} selected={category} onSelect={setCategory} />
      )}

      <BalancedColumns columns={columnCount} gap={gap}>
        <Card title="Endereço do Ciborgue" style={{ display: showNet ? 'flex' : 'none' }}>
          <Field
            label="IPv4 ou endereço .local"
            value={address ?? host}
            onChangeText={setAddress}
            autoCapitalize="none"
            keyboardType="url"
          />
          <Grid minCell={130} maxColumns={2} gap={8}>
            <Action fill title="Testar e salvar" disabled={busy || !ready} active onPress={() => test(address ?? host)} />
            <Action fill title="Usar ciborgue.local" disabled={busy || !ready} onPress={() => test('ciborgue.local')} />
          </Grid>
          <Txt>
            Rede {s?.network ?? '—'} · {s?.ssid || 'SSID indisponível'}
          </Txt>
          <Txt muted>
            {s?.ip || 'IP indisponível'} · {s?.wifi ? metric(s.rssi, ' dBm') : 'RSSI indisponível'}
          </Txt>
        </Card>

        <Card title="Tela" style={{ display: showDev ? 'flex' : 'none' }}>
          <DisplayControls />
        </Card>

        <Card title="Wi-Fi do robô" style={{ display: showNet ? 'flex' : 'none' }}>
          <Field label="Novo SSID" value={ssid} onChangeText={setSsid} autoCapitalize="none" />
          <Field
            label="Nova senha (vazia para rede aberta)"
            value={password}
            onChangeText={setPassword}
            autoCapitalize="none"
            secureTextEntry
            autoComplete="off"
          />
          <Action
            title="Salvar credenciais"
            disabled={disabled || !ssid.trim()}
            onPress={() =>
              confirm(
                'Alterar Wi-Fi',
                'As credenciais serão enviadas por HTTP. O endereço do robô pode mudar depois de reconectar.',
                () =>
                  void a.run(async () => {
                    await send('config', { wifi_ssid: ssid.trim(), wifi_password: password });
                    setPassword('');
                    setSsid('');
                  }, 'Credenciais gravadas no robô. Confira o IP após reconectar.'),
              )
            }
          />
        </Card>

        <Card title="Áudio" style={{ display: showDev ? 'flex' : 'none' }}>
          <AudioControls />
        </Card>

        <Card title="Portal cativo" style={{ display: showNet ? 'flex' : 'none' }}>
          <Txt>
            {s?.portal ? 'Aberto' : 'Fechado'} · {s?.clients ?? '—'} cliente(s)
          </Txt>
          <Txt muted>
            Com o portal aberto, conecte-se ao Wi-Fi Ciborgue-Setup e acesse {s?.apIp || '192.168.4.1'} no navegador.
          </Txt>
          <Grid minCell={130} maxColumns={isCompact ? 2 : 3} gap={8}>
            <Action
              fill
              title="Abrir portal"
              disabled={disabled || s?.portal}
              onPress={() => void a.run(() => send('portal', { action: 'start' }))}
            />
            <Action
              fill
              title="Parar portal"
              disabled={disabled || !s?.portal}
              onPress={() =>
                confirm('Parar portal', 'A conexão com o ponto de acesso será fechada.', () =>
                  void a.run(() => send('portal', { action: 'stop' })),
                )
              }
            />
            <Action
              fill
              title="Abrir no navegador"
              disabled={!s?.portal}
              onPress={() => void a.run(() => Linking.openURL('http://192.168.4.1'), 'Portal aberto no navegador.')}
            />
          </Grid>
        </Card>

        <Card title="Preferências do robô" style={{ display: showDev ? 'flex' : 'none' }}>
          <Field label="Cidade padrão" value={city ?? s?.city ?? ''} onChangeText={setCity} />
          <Action
            title="Salvar cidade"
            disabled={disabled || !city?.trim()}
            onPress={() =>
              void a.run(async () => {
                await send('config', { city: city?.trim() ?? '' });
                setCity(undefined);
              })
            }
          />
          <Toggle
            label="Fast path"
            value={s?.fast ?? false}
            disabled={disabled}
            onChange={fast_path => void a.run(() => send('config', { fast_path }))}
          />
          <Txt muted>{s?.hasKey ? 'Chave Gemini cadastrada.' : 'Chave Gemini não detectada.'}</Txt>
          <Txt muted>
            O firmware recebe credenciais por HTTP. Outros dispositivos na rede podem ler esse tráfego. Use uma rede de confiança.
          </Txt>
          <Field
            label="Nova chave Gemini"
            value={key}
            onChangeText={setKey}
            autoCapitalize="none"
            secureTextEntry
            autoComplete="off"
          />
          <Action
            title="Salvar chave"
            disabled={disabled || !key.trim()}
            onPress={() => {
              const value = key.trim();
              if (value.length <= 10) {
                void a.run(async () => {
                  throw new ApiError('A chave Gemini deve ter mais de 10 caracteres.');
                });
                return;
              }
              confirm('Salvar chave Gemini', 'Enviar a chave ao robô por HTTP nesta rede?', () =>
                void a.run(async () => {
                  await send('config', { gemini_key: value });
                  setKey('');
                }),
              );
            }}
          />
        </Card>

        <Card title="Bluetooth" style={{ display: showNet ? 'flex' : 'none' }}>
          <Txt muted>Ajuste brilho e áudio diretamente pelo celular.</Txt>
          <Toggle
            label="Bluetooth no robô"
            value={s?.bleEnabled ?? false}
            disabled={disabled || s?.bleEnabled === null}
            onChange={enabled => {
              if (enabled) {
                void a.run(() => send('command', { cmd: 'CMD:BLE=1' }), 'Bluetooth ativado no robô.');
                return;
              }
              confirm(
                'Desativar Bluetooth',
                'A interface BLE será desligada até você reativar aqui ou pela porta serial.',
                () => void a.run(() => send('command', { cmd: 'CMD:BLE=0' }), 'Bluetooth desativado no robô.'),
              );
            }}
          />
          <Action title="Abrir Bluetooth" icon="bluetooth-outline" onPress={() => router.navigate('/bluetooth')} />
        </Card>

        <Card title="Rede Multi-Ciborgue" style={{ display: showNet ? 'flex' : 'none' }}>
          <Field
            label="Nome do Ciborgue"
            value={deviceName ?? s?.deviceName ?? ''}
            onChangeText={setDeviceName}
            maxLength={32}
          />
          <Field
            label="Cômodo / Local"
            value={deviceRoom ?? s?.deviceRoom ?? ''}
            onChangeText={setDeviceRoom}
            maxLength={24}
          />
          <Action
            title="Salvar identidade"
            disabled={disabled || !(deviceName ?? s?.deviceName ?? '').trim()}
            onPress={() =>
              void a.run(async () => {
                const cleanName = (deviceName ?? s?.deviceName ?? '').replace(/[|\r\n]/g, ' ').trim();
                const cleanRoom = (deviceRoom ?? s?.deviceRoom ?? '').replace(/[|\r\n]/g, ' ').trim() || 'LAN';
                if (!cleanName) throw new ApiError('Informe um nome válido para o Ciborgue.');
                if (s?.capabilities?.mesh) {
                  await send('config', { device_name: cleanName, device_room: cleanRoom });
                } else {
                  await send('command', { cmd: `CMD:IDENTITY=${cleanName}|${cleanRoom}` });
                }
                setDeviceName(undefined);
                setDeviceRoom(undefined);
              }, 'Identidade LAN salva no robô.')
            }
          />
          <Txt muted>
            A chave de grupo LAN é enviada por HTTP na rede local para autenticar pacotes UDP Multi-Ciborgue.
          </Txt>
          <Field
            label="Chave de grupo LAN (HMAC)"
            value={meshKey}
            onChangeText={setMeshKey}
            autoCapitalize="none"
            secureTextEntry
            autoComplete="off"
            placeholder="Deixe vazio para usar chave padrão"
          />
          <Grid minCell={130} maxColumns={2} gap={8}>
            <Action
              fill
              title="Salvar chave LAN"
              disabled={disabled || !meshKey.trim()}
              onPress={() => {
                const value = meshKey.replace(/[\r\n]/g, '').trim();
                confirm('Salvar chave LAN', 'Atualizar a chave de grupo Multi-Ciborgue neste robô?', () =>
                  void a.run(async () => {
                    if (s?.capabilities?.mesh) {
                      await send('config', { mesh_key: value });
                    } else {
                      await send('command', { cmd: `CMD:MESH_KEY=${value}` });
                    }
                    setMeshKey('');
                  }, 'Chave de grupo LAN atualizada.'),
                );
              }}
            />
            <Action
              fill
              title="Limpar chave"
              disabled={disabled}
              onPress={() =>
                confirm('Limpar chave LAN', 'Restaurar a chave padrão de grupo LAN neste robô?', () =>
                  void a.run(async () => {
                    if (s?.capabilities?.mesh) {
                      await send('config', { mesh_key: '' });
                    } else {
                      await send('command', { cmd: 'CMD:MESH_KEY=' });
                    }
                    setMeshKey('');
                  }, 'Chave de grupo LAN limpa.'),
                )
              }
            />
          </Grid>
          <Action title="Abrir Multi-Ciborgue" icon="git-network-outline" onPress={() => router.navigate('/rede')} />
        </Card>

        {theme && (
          <Card title="Aparência" style={{ display: showSys ? 'flex' : 'none' }}>
            <Choices<keyof typeof themes>
              grid
              minCell={90}
              maxColumns={3}
              items={themes}
              selected={theme.preference}
              disabled={a.pending}
              onSelect={value =>
                void a.run(async () => {
                  await theme.choose(value);
                }, 'Tema salvo neste celular.')
              }
            />
          </Card>
        )}

        <UpdateCard style={{ display: showSys ? 'flex' : 'none' }} />

        <Card title="Manutenção" style={{ display: showSys ? 'flex' : 'none' }}>
          <Action title="Avançado" icon="terminal-outline" onPress={() => router.navigate('/avancado')} />
        </Card>
      </BalancedColumns>

      <View style={[styles.footer, { borderTopColor: c.line }]}>
        <Txt muted style={styles.footerBrand}>
          Café - Sistemas & Softwares
        </Txt>
        <Txt muted style={styles.footerVersion}>
          Ciborgue v{appVersion}
        </Txt>
      </View>
    </Screen>
  );
}

const styles = StyleSheet.create({
  filterScroll: { paddingVertical: 2 },
  filterRow: { flexDirection: 'row', alignItems: 'center', gap: 8 },
  footer: {
    marginTop: 8,
    paddingTop: 14,
    borderTopWidth: StyleSheet.hairlineWidth,
    alignItems: 'center',
    gap: 2,
  },
  footerBrand: { fontSize: 12, lineHeight: 16, fontWeight: '600' },
  footerVersion: { fontSize: 11, lineHeight: 15 },
});
