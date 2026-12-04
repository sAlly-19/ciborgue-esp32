import { act, create, type ReactTestRenderer, type ReactTestRendererJSON } from 'react-test-renderer';
import { useEffect } from 'react';
import { afterEach, expect, test, vi } from 'vitest';
import Settings from '../src/app/configuracoes';
import Dashboard from '../src/app/index';
import { AdaptiveNavigation } from '../src/components/adaptive-nav';
import { Dock, type TabBarProps } from '../src/components/dock';
import { FeedbackProvider } from '../src/components/feedback';
import { ExpressionControls } from '../src/components/robot-controls';
import { RobotFacePreview } from '../src/components/robot-face-preview';
import { Sheet } from '../src/components/sheet';
import { SplashMotion } from '../src/components/splash-screen';
import { ThemeContext } from '../src/components/theme';
import { Action, Card, Grid, Selection, Txt } from '../src/components/ui';
import { UpdateCard } from '../src/components/update-card';
import { facePreviews } from '../src/constants/face-previews';
import { emotions } from '../src/constants/robot';
import { computeLayoutMetrics, resolveSheetMode } from '../src/constants/layout';

let viewport = { width: 390, height: 844, fontScale: 1, scale: 1 };
let mockTelemetry: { data?: Record<string, unknown>; receivedAt?: number } | null = null;
const mockConnection = { host: '192.168.1.50', online: true, syncing: false, ready: true, error: '', busy: false };
const robotStatus = {
  state: 'IDLE',
  emotion: 'HAPPY',
  affection: 80,
  power: 'AWAKE',
  rgb: [0, 255, 255] as [number, number, number],
  volume: 60,
  mute: false,
  chirps: true,
  clock: false,
  revision: 3,
  capabilities: { emotions: null as string[] | null, display: true, lipSync: true, sounds: null as string[] | null },
};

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
  Platform: { OS: 'android' },
  Animated: {
    View: 'AnimatedView',
    Value: class {
      stopAnimation() {}
      setValue() {}
    },
    timing: (_v: unknown, _cfg: unknown) => ({ start: (cb?: (result: { finished: boolean }) => void) => cb?.({ finished: true }), stop() {} }),
    parallel: (anims: { start: (cb?: (result: { finished: boolean }) => void) => void }[]) => ({
      start: (cb?: (result: { finished: boolean }) => void) => {
        anims.forEach(a => a.start());
        cb?.({ finished: true });
      },
      stop() {},
    }),
    sequence: (anims: { start: (cb?: (result: { finished: boolean }) => void) => void }[]) => ({
      start: (cb?: (result: { finished: boolean }) => void) => {
        anims.forEach(a => a.start());
        cb?.({ finished: true });
      },
      stop() {},
    }),
    delay: () => ({ start: (cb?: (result: { finished: boolean }) => void) => cb?.({ finished: true }), stop() {} }),
  },
  Easing: {
    exp: (t: number) => t,
    cubic: (t: number) => t,
    in: (fn: (t: number) => number) => fn,
    out: (fn: (t: number) => number) => fn,
  },
  AccessibilityInfo: { isReduceMotionEnabled: async () => true, addEventListener: () => ({ remove() {} }) },
  Keyboard: { isVisible: () => false, addListener: () => ({ remove() {} }) },
  ActivityIndicator: 'ActivityIndicator',
  PanResponder: { create: (config: unknown) => ({ panHandlers: { _panConfig: config } }) },
  StyleSheet: {
    create: (style: unknown) => style,
    flatten: (style: unknown): Record<string, unknown> => {
      if (!style) return {};
      if (Array.isArray(style)) {
        return Object.assign({}, ...style.flat(Infinity).filter(Boolean));
      }
      return style as Record<string, unknown>;
    },
    hairlineWidth: 0.5,
    absoluteFill: {},
  },
  useColorScheme: () => 'dark',
  useWindowDimensions: () => viewport,
}));
vi.mock('expo-constants', () => ({ default: { expoConfig: { version: '1.0.0' } } }));
vi.mock('expo-file-system', () => ({ File: class {}, Paths: { cache: 'file:///cache' } }));
vi.mock('expo-crypto', () => ({ digest: vi.fn(), CryptoDigestAlgorithm: { SHA256: 'SHA-256' } }));
vi.mock('expo-intent-launcher', () => ({ startActivityAsync: vi.fn() }));
vi.mock('expo-splash-screen', () => ({ preventAutoHideAsync: async () => true, hideAsync: async () => {} }));
vi.mock('expo-router', () => ({
  useRouter: () => ({ navigate: vi.fn() }),
  useFocusEffect: (cb: () => void) => {
    useEffect(cb, [cb]);
  },
}));
vi.mock('@expo/vector-icons', () => ({ Ionicons: 'Ionicons' }));
vi.mock('@react-native-async-storage/async-storage', () => ({ default: {} }));
vi.mock('@react-native-community/slider', () => ({ default: 'Slider' }));
vi.mock('expo-haptics', () => ({
  notificationAsync: async () => {},
  selectionAsync: async () => {},
  impactAsync: async () => {},
  NotificationFeedbackType: { Success: 'success', Error: 'error' },
  ImpactFeedbackStyle: { Light: 'light', Medium: 'medium', Heavy: 'heavy' },
}));
vi.mock('react-native-safe-area-context', () => ({
  useSafeAreaInsets: () => ({ top: 24, bottom: 16, left: 0, right: 0 }),
}));
vi.mock('../src/stores/robot', () => ({
  useConnection: () => mockConnection,
  useConnectionValue: (select: (state: typeof mockConnection) => unknown) => select(mockConnection),
  useTelemetry: () => mockTelemetry,
  useRobot: (select: (state: typeof robotStatus) => unknown) => select(robotStatus),
  send: vi.fn().mockResolvedValue({}),
  read: vi.fn().mockResolvedValue({ pets: 5, chats: 2, label: 'Feliz' }),
  mutate: vi.fn().mockResolvedValue({}),
  refresh: vi.fn().mockResolvedValue(undefined),
  errorText: (e: unknown) => (e instanceof Error ? e.message : String(e)),
}));

Object.assign(globalThis, { IS_REACT_ACT_ENVIRONMENT: true });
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
  viewport = { width: 390, height: 844, fontScale: 1, scale: 1 };
  mockTelemetry = null;
});

test('computeLayoutMetrics classifica corretamente todo o espectro mobile', () => {
  const extraNarrow = computeLayoutMetrics({ width: 320, height: 568, fontScale: 1 });
  expect(extraNarrow.sizeClass).toBe('compact');
  expect(extraNarrow.isExtraNarrow).toBe(true);
  expect(extraNarrow.navMode).toBe('dock');
  expect(extraNarrow.horizontalPadding).toBe(12);
  expect(extraNarrow.useSplitView).toBe(false);

  const phone = computeLayoutMetrics({ width: 390, height: 844, fontScale: 1 });
  expect(phone.sizeClass).toBe('compact');
  expect(phone.isExtraNarrow).toBe(false);
  expect(phone.navMode).toBe('dock');
  expect(phone.useSplitView).toBe(false);

  const landscapePhone = computeLayoutMetrics({ width: 800, height: 360, fontScale: 1 });
  expect(landscapePhone.isShortHeight).toBe(true);
  expect(landscapePhone.navMode).toBe('rail');
  expect(landscapePhone.useSplitView).toBe(false);

  const foldable = computeLayoutMetrics({ width: 680, height: 840, fontScale: 1 });
  expect(foldable.sizeClass).toBe('medium');
  expect(foldable.navMode).toBe('rail');
  expect(foldable.useSplitView).toBe(false);

  const tablet = computeLayoutMetrics({ width: 1024, height: 768, fontScale: 1 });
  expect(tablet.sizeClass).toBe('expanded');
  expect(tablet.navMode).toBe('sidebar');
  expect(tablet.useSplitView).toBe(true);

  const tabletLargeFont = computeLayoutMetrics({ width: 1024, height: 768, fontScale: 1.6 });
  expect(tabletLargeFont.useSplitView).toBe(false);
});

test('resolveSheetMode seleciona apresentação adaptativa por contexto', () => {
  expect(resolveSheetMode(computeLayoutMetrics({ width: 390, height: 844 }), 'auto')).toBe('bottom');
  expect(resolveSheetMode(computeLayoutMetrics({ width: 800, height: 360 }), 'auto')).toBe('compact-dialog');
  expect(resolveSheetMode(computeLayoutMetrics({ width: 680, height: 840 }), 'auto')).toBe('side');
  expect(resolveSheetMode(computeLayoutMetrics({ width: 1024, height: 768 }), 'dialog')).toBe('dialog');
});

test('AdaptiveNavigation alterna entre Dock, Rail e Sidebar preservando badge e sub-rotas', async () => {
  mockTelemetry = { data: { timerTotal: 90 } };
  const routes = ['index', 'tempo', 'chat', 'configuracoes', 'memoria'].map(name => ({ key: name, name }));
  const props = {
    state: { index: 4, routes },
    navigation: { navigate: vi.fn(), emit: () => ({ defaultPrevented: false }) },
  } as unknown as TabBarProps;

  // Compacto retrato -> Dock
  viewport = { width: 360, height: 800, fontScale: 1, scale: 1 };
  await act(async () => {
    component = create(<AdaptiveNavigation {...props} />);
  });
  expect(component!.root.findByProps({ accessibilityRole: 'tab', accessibilityLabel: 'Rotina (Atividade ativa)' }).props.accessibilityState.selected).toBe(true);

  // Paisagem curta -> Navigation Rail
  viewport = { width: 800, height: 360, fontScale: 1, scale: 1 };
  await act(async () => {
    component!.update(<AdaptiveNavigation {...props} />);
  });
  expect(component!.root.findByProps({ accessibilityRole: 'tab', accessibilityLabel: 'Rotina (Atividade ativa)' }).props.accessibilityState.selected).toBe(true);
  expect(JSON.stringify(component!.toJSON())).not.toContain('Ciborgue');

  // Tablet largo -> Sidebar com marca e status de conexão
  viewport = { width: 1024, height: 768, fontScale: 1, scale: 1 };
  await act(async () => {
    component!.update(<AdaptiveNavigation {...props} />);
  });
  expect(component!.root.findByProps({ accessibilityRole: 'tab', accessibilityLabel: 'Rotina (Atividade ativa)' }).props.accessibilityState.selected).toBe(true);
  const json = JSON.stringify(component!.toJSON());
  expect(json).toContain('Ciborgue');
  expect(json).toContain('Online');

  // Sub-rotas cameras e rede devem destacar a aba Início
  const homeSubRoutes = ['index', 'tempo', 'chat', 'configuracoes', 'cameras', 'rede'].map(name => ({ key: name, name }));
  const camProps = { state: { index: 4, routes: homeSubRoutes }, navigation: props.navigation } as unknown as TabBarProps;
  await act(async () => {
    component!.update(<AdaptiveNavigation {...camProps} />);
  });
  expect(component!.root.findByProps({ accessibilityRole: 'tab', accessibilityLabel: 'Início' }).props.accessibilityState.selected).toBe(true);
});

test('Sheet adapta animação e apresentação entre retrato compacto e tablet', () => {
  viewport = { width: 360, height: 800, fontScale: 1, scale: 1 };
  act(() => {
    component = create(
      <FeedbackProvider>
        <Sheet title="LED" onClose={vi.fn()}>
          <Txt>Cor</Txt>
        </Sheet>
      </FeedbackProvider>,
    );
  });
  expect(component!.root.findByType('Modal' as never).props.animationType).toBe('slide');

  viewport = { width: 1024, height: 768, fontScale: 1, scale: 1 };
  act(() => {
    component!.update(
      <FeedbackProvider>
        <Sheet title="LED" onClose={vi.fn()}>
          <Txt>Cor</Txt>
        </Sheet>
      </FeedbackProvider>,
    );
  });
  expect(component!.root.findByType('Modal' as never).props.animationType).toBe('fade');
});

test('Dashboard ativa split-view inline em tablet largo e usa Sheet em celular', async () => {
  viewport = { width: 1024, height: 768, fontScale: 1, scale: 1 };
  await act(async () => {
    component = create(
      <FeedbackProvider>
        <Dashboard />
      </FeedbackProvider>,
    );
  });
  // No modo split-view, ExpressionControls fica montado inline sem Modal
  expect(component!.root.findAllByType('Modal' as never)).toHaveLength(0);
  expect(collectText(component!.toJSON())).toContain('Estado: Ocioso');

  // No celular, não monta inline e abre Sheet Modal ao tocar no atalho
  viewport = { width: 390, height: 844, fontScale: 1, scale: 1 };
  await act(async () => {
    component!.update(
      <FeedbackProvider>
        <Dashboard />
      </FeedbackProvider>,
    );
  });
  expect(collectText(component!.toJSON())).not.toContain('Estado: Ocioso');
  const exprShortcut = component!.root.findByProps({ accessibilityLabel: 'Expressões. Rosto e estado' });
  act(() => exprShortcut.props.onPress());
  expect(component!.root.findAllByType('Modal' as never)).toHaveLength(1);
});

test('Ajustes exibe assinatura discreta da Café, preserva cards filtrados e não contém emojis', () => {
  viewport = { width: 1200, height: 800, fontScale: 1, scale: 1 };
  act(() => {
    component = create(
      <ThemeContext.Provider value={{ dark: true, preference: 'system', choose: vi.fn() }}>
        <FeedbackProvider>
          <Settings />
        </FeedbackProvider>
      </ThemeContext.Provider>,
    );
  });
  const textDump = collectText(component!.toJSON());
  expect(textDump).toContain('Café - Sistemas & Softwares');
  expect(textDump).toContain('Ciborgue v1.0.0');
  expect(/\p{Extended_Pictographic}/u.test(textDump)).toBe(false);

  const visibleCards = () =>
    component!.root
      .findAllByType(Card)
      .filter(card => card.props.style?.display !== 'none')
      .map(card => card.props.title);
  expect(visibleCards().length).toBe(11);
  expect(visibleCards()).toContain('Rede Multi-Ciborgue');

  const sysChoice = component!.root.findAllByType(Selection).find(item => item.props.label === 'Sistema')!;
  act(() => sysChoice.props.onPress());
  expect(visibleCards()).toHaveLength(3);
  expect(visibleCards()).toContain('Aparência');
  expect(visibleCards()).toContain('Atualizações');
  expect(visibleCards()).toContain('Manutenção');
});

test('Grid preenche última linha incompleta com espaçador para manter alinhamento', () => {
  act(() => {
    component = create(
      <Grid role="radiogroup" minCell={133} maxColumns={2}>
        <Txt>Item 1</Txt>
        <Txt>Item 2</Txt>
        <Txt>Item 3</Txt>
      </Grid>,
    );
  });
  const grid = component!.root.findByProps({ accessibilityRole: 'radiogroup' });
  act(() => grid.props.onLayout({ nativeEvent: { layout: { width: 360 } } }));
  const rows = grid.findAll(
    node =>
      Array.isArray(node.props.style) &&
      node.props.style.some((s: Record<string, unknown>) => s?.flexDirection === 'row'),
  );
  expect(rows).toHaveLength(2);
  const spacers = rows[1].findAll(node => node.props.pointerEvents === 'none');
  expect(spacers).toHaveLength(1);
});

test('ExpressionControls com pinnedFooter mantém mini-visor no topo e Aplicar fixo fora do ScrollView', () => {
  viewport = { width: 390, height: 844, fontScale: 1, scale: 1 };
  act(() => {
    component = create(
      <FeedbackProvider>
        <ExpressionControls pinnedFooter />
      </FeedbackProvider>,
    );
  });
  const innerScroll = component!.root.findByType('ScrollView' as never);
  expect(innerScroll.findAllByType(Action)).toHaveLength(0);
  expect(innerScroll.findAllByType(RobotFacePreview)).toHaveLength(0);
  expect(component!.root.findAllByType(RobotFacePreview)).toHaveLength(1);
  const applyButton = component!.root.findAllByType(Action).find(item => item.props.title === 'Aplicar');
  expect(applyButton).toBeDefined();

  const sadOption = component!.root.findAllByType(Selection).find(item => item.props.label === 'Triste');
  act(() => sadOption!.props.onPress());
  expect(collectText(component!.toJSON())).toContain('Rascunho');
});

test('RobotFacePreview exibe mensagem clara quando não há rosto carregado e mapeia todas as 50 faces oficiais', () => {
  for (const id of Object.keys(emotions)) {
    expect(facePreviews[id]).toBeDefined();
  }

  act(() => {
    component = create(<RobotFacePreview hasDraft={false} />);
  });
  const text = collectText(component!.toJSON());
  expect(text).toContain('Escolha um rosto');
  expect(text).toContain('Toque em um estado ou emoção abaixo');
  expect(component!.root.findByType('Image' as never).props.source).toBe(facePreviews.NEUTRAL);

  act(() => {
    component!.update(<RobotFacePreview emotionId="COOL" emotionLabel="Chavoso" hasDraft />);
  });
  expect(component!.root.findByType('Image' as never).props.source).toBe(facePreviews.COOL);

  act(() => {
    component!.update(<RobotFacePreview emotionId="SILENT" emotionLabel="Silencioso" hasDraft />);
  });
  expect(component!.root.findByType('Image' as never).props.source).toBe(facePreviews.SILENT);
});

test('Ajustes usa faixa horizontal de categorias em celular compacto e linha fixa em tablet', () => {
  viewport = { width: 390, height: 844, fontScale: 1, scale: 1 };
  act(() => {
    component = create(
      <FeedbackProvider>
        <Settings />
      </FeedbackProvider>,
    );
  });
  expect(component!.root.findAllByProps({ horizontal: true })).toHaveLength(1);

  viewport = { width: 1024, height: 768, fontScale: 1, scale: 1 };
  act(() => {
    component!.update(
      <FeedbackProvider>
        <Settings />
      </FeedbackProvider>,
    );
  });
  expect(component!.root.findAllByProps({ horizontal: true })).toHaveLength(0);
});

test('Dock flutua com fundo transparente e pointerEvents box-none sem cortar o conteúdo', async () => {
  viewport = { width: 390, height: 844, fontScale: 1, scale: 1 };
  const routes = ['index', 'tempo', 'chat', 'configuracoes'].map(name => ({ key: name, name }));
  const props = {
    state: { index: 0, routes },
    navigation: { navigate: vi.fn(), emit: () => ({ defaultPrevented: false }) },
  } as unknown as TabBarProps;

  await act(async () => {
    component = create(<Dock {...props} />);
  });
  const rootView = component!.toJSON() as { props: Record<string, unknown> };
  expect(rootView.props.pointerEvents).toBe('box-none');
  const styleArr = rootView.props.style as Record<string, unknown>[];
  expect(styleArr[0]).toMatchObject({ position: 'absolute', backgroundColor: 'transparent' });
});

test('SplashMotion exibe marca Ciborgue e Café e encerra com reduceMotion', async () => {
  vi.useFakeTimers();
  const onFinish = vi.fn();
  await act(async () => {
    component = create(<SplashMotion onFinish={onFinish} />);
  });
  const text = collectText(component!.toJSON());
  expect(text).toContain('Ciborgue');
  expect(text).toContain('Café - Sistemas & Softwares');

  await act(async () => {
    vi.advanceTimersByTime(300);
  });
  expect(onFinish).toHaveBeenCalledOnce();
  vi.useRealTimers();
});

test('UpdateCard exibe versão atual, toggle de verificação automática e botão Verificar agora', () => {
  act(() => {
    component = create(
      <FeedbackProvider>
        <UpdateCard />
      </FeedbackProvider>,
    );
  });
  const text = collectText(component!.toJSON());
  expect(text).toContain('Versão atual');
  expect(text).toContain('v1.0.0');
  expect(component!.root.findByProps({ accessibilityLabel: 'Verificar atualizações automaticamente' })).toBeDefined();
  expect(component!.root.findAllByType(Action).find(a => a.props.title === 'Verificar agora')).toBeDefined();
});
