import * as Haptics from 'expo-haptics';
import { useState } from 'react';
import { Pressable, ScrollView, StyleSheet, View } from 'react-native';
import { ApiError, integer, type Body } from '../api/protocol';
import { TOUCH_TARGET } from '../constants/layout';
import { colors, effects, emotions, legacyEmotions, legacySounds, namedEffects, sounds, states, ttsVoices } from '../constants/robot';
import { useResponsive } from '../hooks/use-responsive';
import { send, useRobot } from '../stores/robot';
import { rgb } from '../utils/format';
import { Range } from './range';
import { RobotFacePreview } from './robot-face-preview';
import { Action, Choices, Field, Grid, Notice, Toggle, Txt, useAction, useDisabled, usePalette } from './ui';

function catalog(known: Record<string, string>, supported: string[] | null | undefined, legacy: Record<string, string>) {
  const confirmed = new Set(supported ?? Object.keys(legacy));
  const items = Object.fromEntries(
    [...new Set([...Object.keys(known), ...confirmed])].map(id => {
      const title = Object.hasOwn(known, id)
        ? known[id]
        : id.replace(/_/g, ' ').toLowerCase().replace(/^./, char => char.toUpperCase());
      return [id, confirmed.has(id) ? title : `${title} · Não confirmado`];
    }),
  );
  return { items, confirmed };
}

export function ExpressionControls({ pinnedFooter = false }: { pinnedFooter?: boolean } = {}) {
  const state = useRobot(s => s?.state);
  const emotion = useRobot(s => s?.emotion);
  const revision = useRobot(s => s?.revision ?? 1);
  const supported = useRobot(s => s?.capabilities?.emotions);
  const { items, confirmed } = catalog(emotions, supported, legacyEmotions);
  const { isWideExpanded, isShortHeight } = useResponsive();
  const disabled = useDisabled();
  const a = useAction();
  const c = usePalette();
  const [nextState, setState] = useState<string>();
  const [nextEmotion, setEmotion] = useState<string>();
  const selectedState = nextState ?? state;
  const selectedEmotion = nextEmotion ?? emotion;
  const maxCols = isWideExpanded ? 4 : 3;

  const selectedStateLabel = selectedState ? states[selectedState as keyof typeof states] : undefined;
  const rawEmotionLabel = selectedEmotion
    ? Object.hasOwn(emotions, selectedEmotion)
      ? emotions[selectedEmotion as keyof typeof emotions]
      : selectedEmotion.replace(/_/g, ' ').toLowerCase().replace(/^./, char => char.toUpperCase())
    : undefined;
  const unconfirmed = Boolean(selectedEmotion && !confirmed.has(selectedEmotion));
  const hasDraft = Boolean((nextState && nextState !== state) || (nextEmotion && nextEmotion !== emotion));

  const preview = (
    <RobotFacePreview
      stateId={selectedState}
      stateLabel={selectedStateLabel}
      emotionId={selectedEmotion}
      emotionLabel={rawEmotionLabel}
      hasDraft={hasDraft}
      unconfirmed={unconfirmed}
    />
  );

  const pinPreview = pinnedFooter && !isShortHeight;

  const lists = (
    <>
      {!pinPreview && preview}
      <Txt muted>Estado</Txt>
      <Choices<keyof typeof states>
        grid
        minCell={130}
        maxColumns={maxCols}
        items={states}
        selected={selectedState ?? ''}
        disabledKeys={revision < 2 ? ['BOOT'] : undefined}
        onSelect={value => {
          setState(value);
          void Haptics.selectionAsync?.().catch(() => {});
        }}
      />
      <Txt muted>Emoção</Txt>
      <Choices
        grid
        minCell={130}
        maxColumns={maxCols}
        items={items}
        selected={selectedEmotion ?? ''}
        onSelect={value => {
          setEmotion(value);
          void Haptics.selectionAsync?.().catch(() => {});
        }}
      />
    </>
  );

  const footer = (
    <>
      <Notice text={a.notice} failed={a.failed} />
      <Action
        title={a.failed ? 'Tentar novamente' : 'Aplicar'}
        active
        fill
        pending={a.pending}
        disabled={
          disabled ||
          (!nextState && !nextEmotion) ||
          (!!nextEmotion && !confirmed.has(nextEmotion)) ||
          (nextState === 'BOOT' && revision < 2)
        }
        onPress={() =>
          void a.run(async () => {
            if (nextState && nextState !== state) {
              const result = await send('state', { state: nextState });
              if (result.state !== nextState) throw new ApiError('O robô não confirmou o estado selecionado.');
            }
            if (nextEmotion && nextEmotion !== emotion) {
              if (!confirmed.has(nextEmotion)) throw new ApiError('Esta expressão não está disponível na placa conectada.');
              const result = await send('emotion', { emotion: nextEmotion });
              if (result.emotion !== nextEmotion) throw new ApiError('O robô não confirmou a expressão selecionada.');
            }
            setState(undefined);
            setEmotion(undefined);
          })
        }
      />
    </>
  );

  if (pinnedFooter) {
    return (
      <View style={styles.pinnedContainer}>
        {pinPreview && <View style={styles.pinnedHeader}>{preview}</View>}
        <ScrollView
          style={styles.pinnedScroll}
          keyboardShouldPersistTaps="handled"
          contentContainerStyle={styles.pinnedScrollContent}>
          {lists}
        </ScrollView>
        <View style={[styles.pinnedFooter, { borderTopColor: c.line }]}>{footer}</View>
      </View>
    );
  }

  return (
    <>
      {lists}
      {footer}
    </>
  );
}

const channels = ['Vermelho', 'Verde', 'Azul'];

export function LedControls({ pinnedFooter = false }: { pinnedFooter?: boolean } = {}) {
  const actual = useRobot(s => s?.rgb);
  const revision = useRobot(s => s?.revision ?? 1);
  const [draft, setDraft] = useState<string[]>();
  const [named, setNamed] = useState('');
  const [mode, setMode] = useState<keyof typeof effects>('SOLID');
  const [manual, setManual] = useState(false);
  const disabled = useDisabled();
  const a = useAction();
  const c = usePalette();
  const values = draft ?? (actual ?? [0, 0, 0]).map(String);
  const preview = values.map(value => Math.max(0, Math.min(255, Number(value) || 0)));

  const applyLed = () =>
    void a.run(async () => {
      const [r, g, b] = values.map((v, i) => integer(v, 0, 255, channels[i]));
      await send('led', named ? { color: named, effect: namedEffects[mode] } : { r, g, b, mode });
    });

  const body = (
    <>
      <View
        accessibilityLabel={`Prévia RGB ${preview.join(', ')}`}
        style={{
          height: 66,
          backgroundColor: rgb(preview),
          borderColor: c.line,
          borderRadius: 14,
          borderWidth: 1,
        }}
      />
      <Grid minCell={50} maxColumns={5} gap={10}>
        {Object.entries(colors).map(([name, value]) => (
          <View key={name} style={styles.swatchCell}>
            <Pressable
              accessibilityLabel={name}
              accessibilityRole="button"
              accessibilityState={{ selected: named === name }}
              onPress={() => {
                setNamed(name);
                setDraft(value.map(String));
              }}
              style={{
                width: TOUCH_TARGET,
                height: TOUCH_TARGET,
                borderRadius: TOUCH_TARGET / 2,
                borderWidth: named === name ? 3 : 1,
                borderColor: named === name ? c.text : c.line,
                backgroundColor: rgb(value),
              }}
            />
          </View>
        ))}
      </Grid>
      <Choices<keyof typeof effects>
        grid
        minCell={120}
        maxColumns={4}
        items={effects}
        selected={mode}
        onSelect={setMode}
      />
      <Action title={manual ? 'Ocultar RGB' : 'Ajustar RGB'} onPress={() => setManual(value => !value)} />
      {manual && (
        <Grid minCell={88} maxColumns={3}>
          {channels.map((label, i) => (
            <Field
              key={label}
              label={label}
              value={values[i]}
              keyboardType="number-pad"
              maxLength={3}
              onChangeText={value => {
                setNamed('');
                setDraft(values.map((old, index) => (i === index ? value : old)));
              }}
            />
          ))}
        </Grid>
      )}
    </>
  );

  const footer = (
    <>
      <Notice text={a.notice} failed={a.failed} />
      {revision >= 2 ? (
        <Grid minCell={130} maxColumns={2} gap={8}>
          <Action title={a.failed ? 'Tentar novamente' : 'Aplicar'} active fill pending={a.pending} disabled={disabled} onPress={applyLed} />
          <Action
            title="Restaurar automático"
            fill
            disabled={disabled}
            onPress={() =>
              void a.run(async () => {
                await send('led', { mode: 'STATE' });
                setDraft(undefined);
                setNamed('');
              })
            }
          />
        </Grid>
      ) : (
        <Action title={a.failed ? 'Tentar novamente' : 'Aplicar'} active fill pending={a.pending} disabled={disabled} onPress={applyLed} />
      )}
    </>
  );

  if (pinnedFooter) {
    return (
      <View style={styles.pinnedContainer}>
        <ScrollView
          style={styles.pinnedScroll}
          keyboardShouldPersistTaps="handled"
          contentContainerStyle={styles.pinnedScrollContent}>
          {body}
        </ScrollView>
        <View style={[styles.pinnedFooter, { borderTopColor: c.line }]}>{footer}</View>
      </View>
    );
  }

  return (
    <>
      {body}
      {footer}
    </>
  );
}

export function AudioControls() {
  const volume = useRobot(s => s?.volume ?? 0);
  const mute = useRobot(s => s?.mute ?? false);
  const chirps = useRobot(s => s?.chirps ?? false);
  const sfxPhysical = useRobot(s => s?.sfxPhysical);
  const micVad = useRobot(s => s?.micVad ?? true);
  const wakeThresh = useRobot(s => s?.wakeThresh ?? 75);
  const micRms = useRobot(s => s?.micRms ?? NaN);
  const micListening = useRobot(s => s?.micListening ?? false);
  const ttsVoice = useRobot(s => s?.ttsVoice || 'Puck');
  const availableSounds = useRobot(s => s?.capabilities?.sounds);
  const { items, confirmed } = catalog(sounds, availableSounds, legacySounds);
  const { isWideExpanded } = useResponsive();
  const disabled = useDisabled();
  const a = useAction();
  const [draft, setDraft] = useState<number>();
  const [wakeDraft, setWakeDraft] = useState<number>();
  const [retry, setRetry] = useState<{ endpoint: 'audio' | 'listen'; body: Body; playId?: string }>();
  const [showSounds, setShowSounds] = useState(false);
  const [dragging, setDragging] = useState(false);

  function apply(body: Body, endpoint: 'audio' | 'listen' = 'audio', playId?: string) {
    setRetry({ endpoint, body, playId });
    void a.run(async () => {
      await send(endpoint, body);
      setRetry(undefined);
      setDraft(undefined);
      setWakeDraft(undefined);
    });
  }

  return (
    <>
      {sfxPhysical === false && (
        <Notice text="Áudio físico desativado neste firmware (ENABLE_PHYSICAL_AUDIO = 0)." />
      )}
      {sfxPhysical === true && (
        <>
          <Txt muted>
            Microfone INMP441 · {Number.isFinite(micRms) ? `${Math.round(micRms)} RMS` : 'Sem leitura'}
            {micListening ? ' · Ouvindo' : ''}
          </Txt>
          <Action
            title="Ouvir agora (INMP441)"
            icon="mic-outline"
            active
            disabled={disabled}
            onPress={() => apply({}, 'listen')}
          />
          <Toggle
            label="Escuta contínua (VAD)"
            value={micVad}
            disabled={disabled}
            onChange={mic_vad => apply({ mic_vad })}
          />
          <Txt>Sensibilidade Ciborgue · {wakeDraft ?? wakeThresh}%</Txt>
          <Range
            accessibilityLabel="Sensibilidade Ciborgue"
            minimumValue={50}
            maximumValue={95}
            step={1}
            value={wakeDraft ?? wakeThresh}
            style={{ height: TOUCH_TARGET }}
            disabled={a.pending}
            onValueChange={setWakeDraft}
            onSlidingComplete={value => {
              setWakeDraft(value);
              if (!disabled) apply({ wake_thresh: value });
            }}
          />
          <Txt muted>Voz do robô (Gemini TTS)</Txt>
          <Choices
            grid
            minCell={96}
            maxColumns={3}
            items={ttsVoices}
            selected={ttsVoice}
            disabled={disabled}
            onSelect={tts_voice => apply({ tts_voice })}
          />
          <Grid minCell={135} maxColumns={2} gap={8}>
            <Action
              fill
              title="Testar alto-falante"
              icon="volume-high-outline"
              disabled={disabled}
              onPress={() => apply({ test_speaker: true })}
            />
            <Action
              fill
              title="Testar microfone"
              icon="pulse-outline"
              disabled={disabled}
              onPress={() => apply({ test_mic: true })}
            />
          </Grid>
        </>
      )}
      <Txt>Volume · {draft ?? volume}%</Txt>
      <Range
        accessibilityLabel="Volume"
        minimumValue={0}
        maximumValue={100}
        step={1}
        value={draft ?? volume}
        style={{ height: TOUCH_TARGET }}
        disabled={a.pending}
        onSlidingStart={() => setDragging(true)}
        onValueChange={setDraft}
        onSlidingComplete={value => {
          setDragging(false);
          setDraft(value);
          if (!disabled) apply({ volume: value });
        }}
      />
      {!dragging && !a.pending && draft !== undefined && !retry && (
        <Action title="Enviar volume" disabled={disabled} onPress={() => apply({ volume: draft })} />
      )}
      <Toggle label="Mudo" value={mute} disabled={disabled} onChange={value => apply({ mute: value })} />
      <Toggle label="Chirps ociosos" value={chirps} disabled={disabled} onChange={value => apply({ idle_chirps: value })} />
      <Action title={showSounds ? 'Ocultar sons' : 'Testar um som'} onPress={() => setShowSounds(value => !value)} />
      {showSounds && (
        <Grid minCell={130} maxColumns={isWideExpanded ? 4 : 3}>
          {Object.entries(items).map(([play, title]) => (
            <Action
              key={play}
              title={title}
              icon="play-outline"
              fill
              pending={a.pending && retry?.playId === play}
              disabled={disabled || !confirmed.has(play)}
              onPress={() => apply({ play }, 'audio', play)}
            />
          ))}
        </Grid>
      )}
      <Notice text={a.notice} failed={a.failed} />
      {retry && a.failed && (
        <Action
          title="Tentar novamente"
          disabled={disabled || (!!retry.playId && !confirmed.has(retry.playId))}
          onPress={() => apply(retry.body, retry.endpoint, retry.playId)}
        />
      )}
    </>
  );
}

const styles = StyleSheet.create({
  swatchCell: { alignItems: 'center' },
  pinnedContainer: { flexShrink: 1, gap: 10 },
  pinnedHeader: { flexShrink: 0 },
  pinnedScroll: { flexShrink: 1 },
  pinnedScrollContent: { gap: 12, paddingBottom: 6 },
  pinnedFooter: { flexShrink: 0, borderTopWidth: StyleSheet.hairlineWidth, paddingTop: 12, gap: 10 },
});
