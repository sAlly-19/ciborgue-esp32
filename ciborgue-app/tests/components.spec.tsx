import { act, create, type ReactTestRenderer, type ReactTestRendererJSON } from 'react-test-renderer';
import { useEffect, type ComponentProps } from 'react';
import { afterEach, expect, test, vi } from 'vitest';
import { Countdown } from '../src/components/countdown';
import { Dock } from '../src/components/dock';
import { FeedbackProvider } from '../src/components/feedback';
import { useConfirm } from '../src/components/feedback-context';
import { AudioControls, ExpressionControls } from '../src/components/robot-controls';
import Settings from '../src/app/configuracoes';
import Chat from '../src/app/chat';
import Dashboard from '../src/app/index';
import CamerasScreen from '../src/app/cameras';
import MeshScreen from '../src/app/rede';
import Memory from '../src/app/memoria';
import Time from '../src/app/tempo';
import { Action, Card, ConnectionLine, Grid, Screen, Selection, Toggle, Txt } from '../src/components/ui';

vi.mock('react-native', () => ({
  Text: 'Text',
  TextInput: 'TextInput',
  View: 'View',
  Image: 'Image',
  Modal: 'Modal',
  KeyboardAvoidingView: 'KeyboardAvoidingView',
  ScrollView: 'ScrollView',
  RefreshControl: 'RefreshControl',
  Pressable: 'Pressable',
  Platform: { OS: 'web' },
  Animated: {
    View: 'AnimatedView',
    Value: class { stopAnimation() {} setValue() {} },
    timing: (...args: unknown[]) => { timings(...args); return { start: (cb?: () => void) => cb?.() }; },
    parallel: () => ({ start() {}, stop() {} }),
    sequence: () => ({ start: (cb?: () => void) => cb?.() }),
  },
  AccessibilityInfo: { isReduceMotionEnabled: async () => reduceMotion, addEventListener: () => ({ remove() {} }) },
  Keyboard: { isVisible: () => false, addListener: (event: string, handler: () => void) => {
    keyboardListeners.set(event, handler);
    return { remove: () => keyboardListeners.delete(event) };
  } },
  ActivityIndicator: 'ActivityIndicator',
  PanResponder: {
    create: (config: unknown) => ({ panHandlers: { _panConfig: config } }),
  },
  StyleSheet: { create: (style: unknown) => style, flatten: (style: unknown) => style, hairlineWidth: 0.5, absoluteFill: {} },
  useColorScheme: () => 'dark',
  useWindowDimensions: () => ({ width: 360, height: 800, fontScale, scale: 1 }),
}));
vi.mock('expo-constants', () => ({ default: { expoConfig: { version: '1.0.0' } } }));
vi.mock('expo-file-system', () => ({ File: class {}, Paths: { cache: 'file:///cache' } }));
vi.mock('expo-crypto', () => ({ digest: vi.fn(), CryptoDigestAlgorithm: { SHA256: 'SHA-256' } }));
vi.mock('expo-intent-launcher', () => ({ startActivityAsync: vi.fn() }));
vi.mock('expo-router', () => ({
  useRouter: () => ({ navigate: vi.fn() }),
  useFocusEffect: (cb: () => void) => {
    useEffect(cb, [cb]);
  },
}));
vi.mock('@expo/vector-icons', () => ({ Ionicons: 'Ionicons' }));
vi.mock('@react-native-async-storage/async-storage', () => ({ default: {} }));
vi.mock('@react-native-community/slider', () => ({ default: 'Slider' }));
const hapticsImpact = vi.fn();
vi.mock('expo-haptics', () => ({
  notificationAsync: async () => {},
  selectionAsync: async () => {},
  impactAsync: async (...args: unknown[]) => { hapticsImpact(...args); },
  NotificationFeedbackType: { Success: 'success', Error: 'error' },
  ImpactFeedbackStyle: { Light: 'light', Medium: 'medium', Heavy: 'heavy' },
}));
vi.mock('react-native-safe-area-context', () => ({ useSafeAreaInsets: () => ({ top: 0, bottom: 0, left: 0, right: 0 }) }));
let mockTelemetry: {
  data?: {
    timerTotal?: number;
    pomo?: boolean;
    pomoPhase?: string;
    pomoRemaining?: number;
    pomoTotal?: number;
    goal?: string;
    ringing?: boolean;
  };
  receivedAt?: number;
} | null = null;
const mockRead = vi.fn(async (path: string) => {
  if (path === 'cameras') {
    return {
      viewing: false, activeId: '', activeName: '', activeBadge: 'AO VIVO',
      sentinelEnabled: false, patrolEnabled: false, patrolIntervalS: 10, count: 1,
      cameras: [{ id: 'cam-1', name: 'Portão', mode: 'BRIDGE', sentinel: true, hasUrl: true }],
    };
  }
  if (path === 'mesh') {
    return {
      deviceId: 'cib-1', deviceName: 'Ciborgue Sala', deviceRoom: 'Sala',
      peers: [{ id: 'cib-2', name: 'Ciborgue Quarto', room: 'Quarto', ip: '192.168.1.33', state: 'IDLE', emotion: 'HAPPY', rssi: -52 }],
    };
  }
  if (path === 'tasks') return [{ id: 1, title: 'Revisar LEDs', done: false }];
  if (path === 'memories' || path === 'alarms') return [];
  return { pets: 5, chats: 2, label: 'Feliz' };
});
const mockMutate = vi.fn(async (..._args: unknown[]): Promise<unknown> => ({ ok: true, message: 'OK', peers: [], cameras: [] }));
vi.mock('../src/stores/robot', () => ({
  useConnection: () => mockConnection,
  useConnectionValue: (select: (state: typeof mockConnection) => unknown) => select(mockConnection),
  useTelemetry: () => mockTelemetry,
  useRobot: (select: (state: typeof robotStatus) => unknown) => select(robotStatus),
  send: (...args: unknown[]) => sendCommand(...args),
  mutate: (...args: unknown[]) => mockMutate(...args),
  refresh: vi.fn().mockResolvedValue(undefined),
  read: (path: string, _decode: unknown, _signal?: AbortSignal) => mockRead(path),
  errorText: (e: unknown) => (e instanceof Error ? e.message : String(e)),
}));

Object.assign(globalThis, { IS_REACT_ACT_ENVIRONMENT: true });
let mockConnection: { host?: string; online: boolean; syncing: boolean; ready: boolean; error: string; busy?: boolean } = {
  host: '192.168.1.50', online: false, syncing: false, ready: true, error: 'Confira o Wi-Fi.', busy: false,
};
type MockRobotStatus = {
  state: string;
  emotion: string;
  revision: number;
  capabilities: { emotions: string[] | null; cameraUpsert?: boolean; mesh?: boolean };
  sfxPhysical?: boolean | null;
  micVad?: boolean | null;
  micRms?: number;
  micListening?: boolean;
  ttsVoice?: string;
  bleEnabled?: boolean | null;
  meshPeers?: number;
  camActive?: boolean;
  camSentinel?: boolean;
  camPatrol?: boolean;
};
let robotStatus: MockRobotStatus = { state: 'IDLE', emotion: 'NEUTRAL', revision: 2, capabilities: { emotions: null } };
const sendCommand = vi.fn();
const keyboardListeners = new Map<string, () => void>();
const timings = vi.fn();
let reduceMotion = true;
let fontScale = 1;
let component: ReactTestRenderer | undefined;

function collectText(node: ReactTestRendererJSON | ReactTestRendererJSON[] | null): string {
  if (!node) return '';
  if (Array.isArray(node)) return node.map(collectText).join(' ');
  const children = node.children ?? [];
  if (children.every(child => typeof child === 'string')) return children.join('');
  return children
    .map(child => (typeof child === 'string' ? child : collectText(child)))
    .join(' ');
}

afterEach(() => {
  if (component) act(() => component?.unmount());
  component = undefined;
  vi.useRealTimers();
  reduceMotion = true;
  fontScale = 1;
  mockTelemetry = null;
  mockConnection = { host: '192.168.1.50', online: false, syncing: false, ready: true, error: 'Confira o Wi-Fi.', busy: false };
  robotStatus = { state: 'IDLE', emotion: 'NEUTRAL', revision: 2, capabilities: { emotions: null } };
  sendCommand.mockClear();
  mockMutate.mockClear();
  mockRead.mockClear();
});

test('a linha de conexão mantém o estado online estável durante a consulta periódica', () => {
  act(() => { component = create(<ConnectionLine />); });
  expect(JSON.stringify(component?.toJSON())).toContain('Offline');
  mockConnection = { online: true, syncing: true, ready: true, error: '' };
  act(() => component?.update(<ConnectionLine />));
  expect(JSON.stringify(component?.toJSON())).toContain('Online');
  expect(JSON.stringify(component?.toJSON())).not.toContain('ActivityIndicator');
});

test('o cabeçalho fica fora da rolagem e mostra a conexão própria do Bluetooth', () => {
  const back = vi.fn();
  act(() => { component = create(<Screen title="Bluetooth" showConnection={false} onBack={back}
    status={{ label: 'Conectado', tone: 'active', icon: 'bluetooth-outline' }}><Txt>Brilho</Txt></Screen>); });
  const root = component!.root;
  const scroll = root.findByProps({ keyboardShouldPersistTaps: 'handled' });
  expect(scroll.findAllByProps({ accessibilityRole: 'header' })).toHaveLength(0);
  expect(root.findByProps({ accessibilityRole: 'header' }).props.children).toBe('Bluetooth');
  expect(JSON.stringify(component?.toJSON())).toContain('Conectado');
  act(() => root.findByProps({ accessibilityLabel: 'Voltar' }).props.onPress());
  expect(back).toHaveBeenCalledOnce();
});

test('o botão indisponível tem semântica acessível', () => {
  act(() => { component = create(<Action title="Salvar" disabled onPress={vi.fn()} />); });
  expect(component?.toJSON()).toMatchObject({ props: { accessibilityRole: 'button', accessibilityState: { disabled: true }, disabled: true } });
});

test('a grade mantém colunas iguais em linhas flexbox e vira coluna única com fonte ampliada', () => {
  const render = () => <Grid role="radiogroup" minCell={133} maxColumns={3}><Txt>A</Txt><Txt>B</Txt></Grid>;
  act(() => { component = create(render()); });
  const grid = () => component!.root.findByProps({ accessibilityRole: 'radiogroup' });
  act(() => grid().props.onLayout({ nativeEvent: { layout: { width: 300 } } }));
  const rows = () => grid().findAll(node => Array.isArray(node.props.style) && node.props.style.some((s: Record<string, unknown>) => s?.flexDirection === 'row'));
  const flexCells = () => grid().findAll(node => node.props.style?.flex === 1 && node.props.style?.minWidth === 0);
  const singleCells = () => grid().findAll(node => node.props.style?.width === '100%' && !Array.isArray(node.props.style) && node.props.style?.flexDirection !== 'row');
  expect(rows()).toHaveLength(1);
  expect(flexCells()).toHaveLength(2);
  fontScale = 1.5;
  act(() => component?.update(render()));
  expect(rows()).toHaveLength(0);
  expect(singleCells()).toHaveLength(2);
});

test('Expressões inclui novidades anunciadas e sinaliza opções ainda não confirmadas', () => {
  act(() => { component = create(<ExpressionControls />); });
  const options = () => component!.root.findAllByType(Selection).map(item => item.props.label);
  expect(options()).toContain('Curioso · Não confirmado');
  expect(options()).toContain('Perplexo · Não confirmado');
  robotStatus.capabilities.emotions = ['CURIOUS', 'PERPLEXED', 'NEW_FACE'];
  try {
    act(() => component?.update(<ExpressionControls />));
    expect(options()).toContain('Curioso');
    expect(options()).toContain('Perplexo');
    expect(options()).toContain('Cético · Não confirmado');
    expect(options()).toContain('New face');
    expect(options()).toContain('Feliz · Não confirmado');
  } finally {
    robotStatus.capabilities.emotions = null;
  }
});

test('a prévia de expressão mantém o rascunho offline e só envia após Aplicar', async () => {
  mockConnection = { online: false, syncing: false, ready: true, error: '' };
  sendCommand.mockResolvedValue({ emotion: 'HAPPY' });
  act(() => { component = create(<ExpressionControls />); });
  const action = (title: string) => component!.root.findAllByType(Action).find(item => item.props.title === title)!;
  const happy = () => component!.root.findAllByType(Selection).find(item => item.props.label === 'Feliz')!;
  act(() => happy().props.onPress());
  expect(happy().props.checked).toBe(true);
  expect(action('Aplicar').props.disabled).toBe(true);
  expect(sendCommand).not.toHaveBeenCalled();
  mockConnection = { ...mockConnection, online: true };
  act(() => component?.update(<ExpressionControls />));
  expect(happy().props.checked).toBe(true);
  await act(async () => action('Aplicar').props.onPress());
  expect(sendCommand).toHaveBeenCalledExactlyOnceWith('emotion', { emotion: 'HAPPY' });
});

test('os controles personalizados expõem papéis e estados de acessibilidade', () => {
  const onChange = vi.fn();
  act(() => { component = create(<>
    <Toggle label="Sons" value={false} onChange={onChange} />
    <Selection label="Seg" kind="checkbox" checked onPress={() => {}} />
    <Selection label="Claro" kind="radio" checked={false} onPress={() => {}} />
  </>); });
  const find = (role: string) => component!.root.findByProps({ accessibilityRole: role });
  expect(find('checkbox').props.accessibilityState.checked).toBe(true);
  expect(find('radio').props.accessibilityState.checked).toBe(false);
  act(() => find('switch').props.onPress());
  expect(onChange).toHaveBeenCalledWith(true);
});

test('o diálogo do app executa a ação apenas após confirmação', () => {
  const onDelete = vi.fn();
  function Example() {
    const confirm = useConfirm('danger');
    return <Action title="Excluir" onPress={() => confirm('Excluir registro', 'Apagar o registro?', onDelete)} />;
  }
  act(() => { component = create(<FeedbackProvider><Example /></FeedbackProvider>); });
  const press = (title: string) => act(() => component!.root.findAllByType(Action).find(item => item.props.title === title)!.props.onPress());
  press('Excluir');
  expect(onDelete).not.toHaveBeenCalled();
  press('Cancelar');
  expect(onDelete).not.toHaveBeenCalled();
  press('Excluir');
  press('Confirmar');
  expect(onDelete).toHaveBeenCalledTimes(1);
});

test('o Dock seleciona o destino pai e desaparece com o teclado aberto', async () => {
  const routes = ['index', 'tempo', 'chat', 'configuracoes', 'memoria'].map(name => ({ key: name, name }));
  const navigate = vi.fn();
  const props = {
    state: { index: 4, routes },
    navigation: { navigate, emit: () => ({ defaultPrevented: false }) },
  } as unknown as ComponentProps<typeof Dock>;
  await act(async () => { component = create(<Dock {...props} />); });
  const tab = (label: string) => component!.root.findByProps({ accessibilityRole: 'tab', accessibilityLabel: label });
  expect(tab('Rotina').props.accessibilityState.selected).toBe(true);
  const labels = () => component!.root.findAllByProps({ numberOfLines: 1 }).map(item => item.props.children);
  expect(labels()).toEqual(['Início', 'Rotina', 'IA', 'Ajustes']);
  for (const title of ['Início', 'Rotina', 'IA', 'Ajustes']) expect(tab(title)).toBeDefined();
  timings.mockClear();
  act(() => component!.root.findAll(node => typeof node.props.onLayout === 'function')[0].props.onLayout({ nativeEvent: { layout: { width: 300 } } }));
  act(() => tab('Início').props.onPress());
  expect(navigate).toHaveBeenCalledWith('index');
  act(() => keyboardListeners.get('keyboardDidShow')?.());
  expect(component?.toJSON()).toBe(null);
  act(() => keyboardListeners.get('keyboardDidHide')?.());
  expect(tab('Rotina').props.accessibilityState.selected).toBe(true);
  act(() => component?.update(<Dock {...props} state={{ ...props.state, index: 2 }} />));
  expect(labels()).toEqual(['Início', 'Rotina', 'IA', 'Ajustes']);
  expect(tab('IA').props.accessibilityState.selected).toBe(true);
  expect(timings).not.toHaveBeenCalled();
});

test('o Dock anima posição e largura juntas ao trocar de aba', async () => {
  reduceMotion = false;
  const routes = ['index', 'tempo', 'chat', 'configuracoes'].map(name => ({ key: name, name }));
  const props = { state: { index: 0, routes }, navigation: {} } as unknown as ComponentProps<typeof Dock>;
  await act(async () => { component = create(<Dock {...props} />); });
  act(() => component!.root.findAll(node => typeof node.props.onLayout === 'function')[0].props.onLayout({ nativeEvent: { layout: { width: 300 } } }));
  timings.mockClear();
  act(() => component?.update(<Dock {...props} state={{ ...props.state, index: 2 }} />));
  expect(timings.mock.calls.map(call => call[1].toValue)).toEqual([60, 60, 120, 60, 120, 120]);
});

test('a contagem desce com o relógio e nunca fica negativa', () => {
  vi.useFakeTimers();
  vi.setSystemTime(100_000);
  act(() => { component = create(<Countdown seconds={2} receivedAt={100_000} />); });
  expect(JSON.stringify(component?.toJSON())).toContain('00:00:02');
  act(() => { vi.advanceTimersByTime(3500); });
  expect(JSON.stringify(component?.toJSON())).toContain('00:00:00');
});

test('a tela de ajustes permite filtrar cards por categoria de forma organizada', () => {
  act(() => { component = create(<Settings />); });
  const visibleTitles = () => component!.root.findAllByType(Card)
    .filter(card => card.props.style?.display !== 'none')
    .map(card => card.props.title);

  const redeBtn = component!.root.findAllByType(Selection).find(item => item.props.label.includes('Rede'))
    ?? component!.root.findAllByType(Action).find(item => item.props.title?.includes('Rede'));
  expect(redeBtn).toBeDefined();

  act(() => redeBtn!.props.onPress());
  expect(visibleTitles()).toContain('Endereço do Ciborgue');
  expect(visibleTitles()).toContain('Wi-Fi do robô');
  expect(visibleTitles()).not.toContain('Áudio');

  const dispBtn = component!.root.findAllByType(Selection).find(item => item.props.label.includes('Dispositivo'))
    ?? component!.root.findAllByType(Action).find(item => item.props.title?.includes('Dispositivo'));
  act(() => dispBtn!.props.onPress());
  expect(visibleTitles()).toContain('Áudio');
  expect(visibleTitles()).toContain('Tela');
  expect(visibleTitles()).not.toContain('Wi-Fi do robô');
});

test('o Dock exibe indicador de atividade na aba Rotina quando houver timer ou alarme ativo', async () => {
  mockTelemetry = { data: { timerTotal: 120 } };
  const routes = ['index', 'tempo', 'chat', 'configuracoes'].map(name => ({ key: name, name }));
  const props = {
    state: { index: 0, routes },
    navigation: { navigate: vi.fn(), emit: () => ({ defaultPrevented: false }) },
  } as unknown as ComponentProps<typeof Dock>;
  await act(async () => { component = create(<Dock {...props} />); });
  const tempoTab = component!.root.findByProps({ accessibilityRole: 'tab', accessibilityLabel: 'Rotina (Atividade ativa)' });
  expect(tempoTab).toBeDefined();
  mockTelemetry = null;
});

test('o Chat exibe chips deslizantes de atalho que preenchem a mensagem ao tocar', () => {
  act(() => { component = create(<FeedbackProvider><Chat /></FeedbackProvider>); });
  const scroll = component!.root.findByProps({ accessibilityLabel: 'Sugestões de perguntas rápidas' });
  expect(scroll.props.horizontal).toBe(true);

  const chip = component!.root.findAllByProps({ accessibilityRole: 'button' }).find(item => item.props.accessibilityLabel === 'Como você está?');
  expect(chip).toBeDefined();

  act(() => chip!.props.onPress());
  const input = component!.root.findByProps({ accessibilityLabel: 'Mensagem' });
  expect(input.props.value).toBe('Como você está?');
});

test('o Screen suporta gesto de deslizar da borda esquerda para voltar', () => {
  const onBack = vi.fn();
  act(() => {
    component = create(<Screen title="Detalhes" onBack={onBack}><Txt>Conteúdo</Txt></Screen>);
  });
  const root = component!.root.children[0] as unknown as { props: { _panConfig?: {
    onMoveShouldSetPanResponder?: (e: unknown, g: { x0: number; moveX?: number; dx: number; dy: number }) => boolean;
    onPanResponderRelease?: (e: unknown, g: { dx: number; dy?: number }) => void;
  } } };
  const panConfig = root.props._panConfig;
  expect(panConfig).toBeDefined();
  // Valid edge touch: moveX 55, dx 30 -> startX is 25 <= 40
  expect(panConfig!.onMoveShouldSetPanResponder!(null, { x0: 0, moveX: 55, dx: 30, dy: 5 })).toBe(true);
  // Mid-screen touch where x0 might be 0 prior to grant, but moveX is 150, dx 30 -> startX is 120 > 40
  expect(panConfig!.onMoveShouldSetPanResponder!(null, { x0: 0, moveX: 150, dx: 30, dy: 5 })).toBe(false);

  panConfig!.onPanResponderRelease!(null, { dx: 80, dy: 5 });
  expect(onBack).toHaveBeenCalledOnce();
});

test('o Chat configura keyboardShouldPersistTaps handled no ScrollView de chips', () => {
  act(() => { component = create(<FeedbackProvider><Chat /></FeedbackProvider>); });
  const scroll = component!.root.findByProps({ accessibilityLabel: 'Sugestões de perguntas rápidas' });
  expect(scroll.props.keyboardShouldPersistTaps).toBe('handled');
});

test('o Dashboard dispara o envio de carinho com feedback e pulso tátil', async () => {
  mockConnection = { online: true, syncing: false, ready: true, error: '' };
  sendCommand.mockResolvedValue({});
  act(() => { component = create(<FeedbackProvider><Dashboard /></FeedbackProvider>); });
  const petButton = component!.root.findByProps({ accessibilityLabel: 'Carinho. Enviar agora' });
  expect(petButton).toBeDefined();

  await act(async () => { petButton.props.onPress(); });
  expect(sendCommand).toHaveBeenCalledWith('pet');
  expect(hapticsImpact).toHaveBeenCalledWith('medium');
});

test('CamerasScreen exibe câmeras, envia comandos e cadastra câmera HTTP JPEG sem emojis', async () => {
  mockConnection = { host: '192.168.1.50', online: true, syncing: false, ready: true, error: '', busy: false };
  robotStatus = { state: 'IDLE', emotion: 'NEUTRAL', revision: 3, capabilities: { emotions: null, cameraUpsert: true } };
  mockMutate.mockResolvedValue({
    viewing: true, activeId: 'cam-1', activeName: 'Portão', activeBadge: 'AO VIVO',
    sentinelEnabled: false, patrolEnabled: false, patrolIntervalS: 10, count: 1,
    cameras: [{ id: 'cam-1', name: 'Portão', mode: 'BRIDGE', sentinel: true, hasUrl: true }],
  });

  await act(async () => { component = create(<FeedbackProvider><CamerasScreen /></FeedbackProvider>); });
  const text = collectText(component!.toJSON());
  expect(text).toContain('Portão');
  expect(/\p{Extended_Pictographic}/u.test(text)).toBe(false);

  const viewBtn = component!.root.findAllByType(Action).find(a => a.props.title === 'Ver no visor')!;
  await act(async () => { viewBtn.props.onPress(); });
  expect(mockMutate).toHaveBeenCalledWith('cameras', { action: 'view', id: 'cam-1' }, expect.any(Function));

  const addBtn = component!.root.findAllByType(Action).find(a => a.props.title === 'Nova câmera HTTP')!;
  act(() => { addBtn.props.onPress(); });
  const nameInput = component!.root.findByProps({ accessibilityLabel: 'Nome da câmera' });
  const urlInput = component!.root.findByProps({ accessibilityLabel: 'URL HTTP JPEG' });
  act(() => {
    nameInput.props.onChangeText('Garagem');
    urlInput.props.onChangeText('http://192.168.1.99/snapshot.jpg');
  });
  const saveBtn = component!.root.findAllByType(Action).find(a => a.props.title === 'Salvar câmera')!;
  await act(async () => { saveBtn.props.onPress(); });
  expect(mockMutate).toHaveBeenCalledWith(
    'cameras',
    { action: 'upsert', id: 'mob-garagem', name: 'Garagem', snapshot_url: 'http://192.168.1.99/snapshot.jpg', mode: 'DIRECT', sentinel: false },
    expect.any(Function),
  );
});

test('MeshScreen descobre colegas LAN e envia ações Multi-Ciborgue sem emojis', async () => {
  mockConnection = { host: '192.168.1.50', online: true, syncing: false, ready: true, error: '', busy: false };
  robotStatus = { state: 'IDLE', emotion: 'NEUTRAL', revision: 3, capabilities: { emotions: null, mesh: true } };
  mockMutate.mockResolvedValue({ ok: true, message: 'Enviado', peers: [] });

  await act(async () => { component = create(<FeedbackProvider><MeshScreen /></FeedbackProvider>); });
  const text = collectText(component!.toJSON());
  expect(text).toContain('Ciborgue Quarto');
  expect(/\p{Extended_Pictographic}/u.test(text)).toBe(false);

  const discoverBtn = component!.root.findAllByType(Action).find(a => a.props.title === 'Buscar colegas')!;
  await act(async () => { discoverBtn.props.onPress(); });
  expect(mockMutate).toHaveBeenCalledWith('mesh', { action: 'discover' }, expect.any(Function), 12000);

  const intercomInput = component!.root.findByProps({ accessibilityLabel: 'Recado para exibir e falar no alvo' });
  act(() => { intercomInput.props.onChangeText('Hora do café'); });
  const sendBtn = component!.root.findAllByType(Action).find(a => a.props.title === 'Enviar recado')!;
  await act(async () => { sendBtn.props.onPress(); });
  expect(mockMutate).toHaveBeenCalledWith('mesh', { action: 'intercom', target: '*', message: 'Hora do café' }, expect.any(Function), 12000);

  const rpsBtn = component!.root.findAllByType(Action).find(a => a.props.title === 'Pedra-Papel-Tesoura')!;
  await act(async () => { rpsBtn.props.onPress(); });
  expect(mockMutate).toHaveBeenCalledWith('mesh', { action: 'choreo', target: '*', mode: 'rps_game' }, expect.any(Function), 12000);
});

test('Paridades: Tarefas no visor, fase do Pomodoro e aviso de áudio físico', async () => {
  mockConnection = { host: '192.168.1.50', online: true, syncing: false, ready: true, error: '', busy: false };
  robotStatus = { state: 'IDLE', emotion: 'NEUTRAL', revision: 3, capabilities: { emotions: null }, sfxPhysical: false };

  await act(async () => { component = create(<FeedbackProvider><Memory /></FeedbackProvider>); });
  const cardBtn = component!.root.findAllByType(Action).find(a => a.props.title === 'Mostrar tarefas no visor')!;
  await act(async () => { cardBtn.props.onPress(); });
  expect(sendCommand).toHaveBeenCalledWith('command', { cmd: 'CMD:TASKS_CARD' });

  mockTelemetry = { data: { pomo: true, pomoPhase: 'FOCUS', pomoRemaining: 1200, pomoTotal: 1500, goal: 'Leitura' }, receivedAt: Date.now() };
  await act(async () => { component!.update(<FeedbackProvider><Time /></FeedbackProvider>); });
  const timeText = collectText(component!.toJSON());
  expect(timeText).toContain('Foco');
  expect(timeText).toContain('00:25:00');

  await act(async () => { component!.update(<FeedbackProvider><AudioControls /></FeedbackProvider>); });
  expect(collectText(component!.toJSON())).toContain('ENABLE_PHYSICAL_AUDIO = 0');

  robotStatus = { ...robotStatus, sfxPhysical: true, micVad: true, micRms: 285, ttsVoice: 'Puck' };
  await act(async () => { component!.update(<FeedbackProvider><AudioControls /></FeedbackProvider>); });
  const physText = collectText(component!.toJSON());
  expect(physText).toContain('285 RMS');
  expect(physText).toContain('Ouvir agora (INMP441)');
  expect(/\p{Extended_Pictographic}/u.test(physText)).toBe(false);
  const listenBtn = component!.root.findAllByType(Action).find(a => a.props.title === 'Ouvir agora (INMP441)')!;
  await act(async () => { listenBtn.props.onPress(); });
  expect(sendCommand).toHaveBeenCalledWith('listen', {});
});

