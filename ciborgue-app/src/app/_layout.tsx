import { Ionicons } from '@expo/vector-icons';
import { Tabs } from 'expo-router';
import * as SplashScreen from 'expo-splash-screen';
import { StatusBar } from 'expo-status-bar';
import { useEffect, useRef, useState } from 'react';
import { AdaptiveNavigation } from '../components/adaptive-nav';
import { dockTabs } from '../components/dock';
import { FeedbackProvider } from '../components/feedback';
import { useFeedback } from '../components/feedback-context';
import { SplashMotion } from '../components/splash-screen';
import { ThemeContext, usePalette, useThemePreference } from '../components/theme';
import { useResponsive } from '../hooks/use-responsive';
import { startRobot } from '../stores/robot';
import { initUpdater, useUpdater } from '../stores/updater';

void SplashScreen.preventAutoHideAsync?.().catch(() => {});

export default function Layout() {
  useEffect(startRobot, []);
  useEffect(initUpdater, []);
  const [showSplash, setShowSplash] = useState(true);
  const theme = useThemePreference();
  return (
    <ThemeContext.Provider value={theme}>
      <FeedbackProvider>
        <Navigation />
        <UpdateNotice ready={!showSplash} />
        {showSplash && <SplashMotion onFinish={() => setShowSplash(false)} />}
      </FeedbackProvider>
    </ThemeContext.Provider>
  );
}

function UpdateNotice({ ready }: { ready: boolean }) {
  const showToast = useFeedback()?.showToast;
  const { status, latest } = useUpdater();
  const notifiedVersion = useRef<string | null>(null);

  useEffect(() => {
    if (!ready || status !== 'available' || !latest) return;
    if (notifiedVersion.current === latest.version) return;
    notifiedVersion.current = latest.version;
    showToast?.({
      message: `Nova versão v${latest.version} disponível em Ajustes.`,
      tone: 'info',
    });
  }, [latest, ready, showToast, status]);

  return null;
}

function Navigation() {
  const c = usePalette();
  const { navMode } = useResponsive();
  return (
    <>
      <StatusBar style={c.dark ? 'light' : 'dark'} />
      <Tabs
        tabBar={props => <AdaptiveNavigation {...props} />}
        screenOptions={{
          headerShown: false,
          sceneStyle: { backgroundColor: c.bg },
          tabBarPosition: navMode === 'dock' ? 'bottom' : 'left',
        }}>
        {dockTabs.map(({ name, title, icon }) => (
          <Tabs.Screen
            key={name}
            name={name}
            options={{
              title,
              tabBarIcon: ({ color }) => <Ionicons name={icon} color={color} size={23} />,
            }}
          />
        ))}
        {['expressoes', 'leds', 'cameras', 'rede', 'memoria', 'avancado', 'bluetooth'].map(name => (
          <Tabs.Screen key={name} name={name} options={{ href: null }} />
        ))}
      </Tabs>
    </>
  );
}
