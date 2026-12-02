import { Ionicons } from '@expo/vector-icons';
import { type ComponentProps, useState } from 'react';
import { ActivityIndicator, Pressable, StyleSheet, Text, TextInput, View } from 'react-native';
import { TOUCH_TARGET } from '../../constants/layout';
import { usePalette } from '../theme';
import { Grid, Row } from './layout';
import { Txt } from './typography';

export type IconName = ComponentProps<typeof Ionicons>['name'];

export function Action({
  title,
  onPress,
  active,
  disabled,
  icon,
  variant,
  pending,
  fill = false,
}: {
  title: string;
  onPress: () => void;
  active?: boolean;
  disabled?: boolean;
  icon?: IconName;
  variant?: 'primary' | 'secondary' | 'danger';
  pending?: boolean;
  fill?: boolean;
}) {
  const c = usePalette();
  const kind = variant ?? (active ? 'primary' : 'secondary');
  const unavailable = disabled || pending;
  const mutedPrimary = kind === 'primary' && unavailable && !pending;
  const foreground = mutedPrimary ? c.muted : kind === 'primary' ? c.ink : kind === 'danger' ? c.danger : c.text;
  const background = mutedPrimary ? c.track : kind === 'primary' ? c.accent : kind === 'danger' ? c.dangerTint : c.surface;
  const borderColor = mutedPrimary ? c.line : kind === 'secondary' ? c.line : background;

  return (
    <Pressable
      accessibilityRole="button"
      accessibilityState={{ disabled: unavailable, selected: active, busy: pending }}
      disabled={unavailable}
      onPress={onPress}
      style={({ pressed }) => [
        styles.button,
        styles.actionButton,
        fill && styles.fillCell,
        {
          borderColor,
          backgroundColor: background,
          opacity: mutedPrimary ? 0.85 : unavailable && !pending ? 0.5 : pressed ? 0.72 : 1,
        },
      ]}>
      {pending ? (
        <ActivityIndicator size="small" color={foreground} />
      ) : (
        icon && <Ionicons name={icon} size={17} color={foreground} />
      )}
      <Text style={{ color: foreground, fontWeight: '700', flexShrink: 1, textAlign: 'center' }}>{title}</Text>
    </Pressable>
  );
}

export function Choices<T extends string>({
  items,
  selected,
  onSelect,
  disabled,
  disabledKeys,
  grid,
  minCell = 133,
  maxColumns = 3,
}: {
  items: Record<T, string>;
  selected?: string;
  onSelect: (key: T) => void;
  disabled?: boolean;
  disabledKeys?: readonly T[];
  grid?: boolean;
  minCell?: number;
  maxColumns?: number;
}) {
  if (selected === undefined) {
    return (
      <Row>
        {(Object.keys(items) as T[]).map(key => (
          <Action
            key={key}
            title={items[key]}
            onPress={() => onSelect(key)}
            disabled={disabled || disabledKeys?.includes(key)}
          />
        ))}
      </Row>
    );
  }
  const options = (Object.keys(items) as T[]).map(key => (
    <Selection
      key={key}
      label={items[key]}
      kind="radio"
      checked={key === selected}
      onPress={() => onSelect(key)}
      disabled={disabled || disabledKeys?.includes(key)}
      fill={grid}
    />
  ));
  return grid ? (
    <Grid role="radiogroup" minCell={minCell} maxColumns={maxColumns}>
      {options}
    </Grid>
  ) : (
    <View accessibilityRole="radiogroup" style={styles.choicesRow}>
      {options}
    </View>
  );
}

export function Selection({
  label,
  checked,
  onPress,
  disabled,
  kind,
  fill = false,
  centered = false,
}: {
  label: string;
  checked: boolean;
  onPress: () => void;
  disabled?: boolean;
  kind: 'radio' | 'checkbox';
  fill?: boolean;
  centered?: boolean;
}) {
  const c = usePalette();
  return (
    <Pressable
      accessibilityRole={kind}
      accessibilityState={{ checked, disabled }}
      disabled={disabled}
      onPress={onPress}
      style={({ pressed }) => [
        styles.button,
        centered && styles.centeredButton,
        fill && styles.fillCell,
        {
          borderColor: checked ? c.accent : c.line,
          backgroundColor: checked ? c.tint : c.surface,
          opacity: disabled ? 0.5 : pressed ? 0.75 : 1,
        },
      ]}>
      <Ionicons
        name={
          kind === 'radio'
            ? checked
              ? 'radio-button-on-outline'
              : 'radio-button-off-outline'
            : checked
              ? 'checkbox-outline'
              : 'square-outline'
        }
        size={17}
        color={checked ? c.accent : c.muted}
      />
      <Text style={{ flexShrink: 1, color: c.text, fontWeight: checked ? '700' : '500' }}>{label}</Text>
    </Pressable>
  );
}

export function Field({ label, onFocus, onBlur, ...props }: ComponentProps<typeof TextInput> & { label: string }) {
  const c = usePalette();
  const [focused, setFocused] = useState(false);

  return (
    <View style={styles.field}>
      <Txt muted>{label}</Txt>
      <TextInput
        accessibilityLabel={label}
        placeholderTextColor={c.muted}
        autoCorrect={false}
        underlineColorAndroid="transparent"
        selectionColor={c.accent}
        {...props}
        onFocus={event => {
          setFocused(true);
          onFocus?.(event);
        }}
        onBlur={event => {
          setFocused(false);
          onBlur?.(event);
        }}
        style={[
          styles.input,
          {
            color: c.text,
            backgroundColor: c.bg,
            borderColor: focused ? c.accent : c.line,
            opacity: props.editable === false ? 0.58 : 1,
          },
          props.style,
        ]}
      />
    </View>
  );
}

export function Toggle({
  label,
  value,
  onChange,
  disabled,
}: {
  label: string;
  value: boolean;
  onChange: (next: boolean) => void;
  disabled?: boolean;
}) {
  const c = usePalette();
  return (
    <Pressable
      accessibilityRole="switch"
      accessibilityLabel={label}
      accessibilityState={{ checked: value, disabled }}
      disabled={disabled}
      onPress={() => onChange(!value)}
      style={({ pressed }) => [styles.toggle, { opacity: disabled ? 0.5 : pressed ? 0.75 : 1 }]}>
      <Txt style={{ flex: 1 }}>{label}</Txt>
      <View
        style={[
          styles.track,
          { backgroundColor: value ? c.accent : c.line, alignItems: value ? 'flex-end' : 'flex-start' },
        ]}>
        <View style={[styles.thumb, { backgroundColor: value ? c.ink : c.surface }]}>
          {value && <Ionicons name="checkmark" size={13} color={c.accent} />}
        </View>
      </View>
    </Pressable>
  );
}

const styles = StyleSheet.create({
  choicesRow: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 8 },
  fillCell: { flexGrow: 1 },
  button: {
    paddingHorizontal: 14,
    paddingVertical: 10,
    minHeight: TOUCH_TARGET,
    borderWidth: 1,
    borderRadius: 12,
    flexDirection: 'row',
    gap: 7,
    alignItems: 'center',
  },
  actionButton: {
    justifyContent: 'center',
  },
  centeredButton: {
    justifyContent: 'center',
    paddingHorizontal: 8,
    gap: 5,
  },
  field: { minWidth: 72, flexGrow: 1, gap: 5 },
  input: { padding: 11, borderWidth: 1, borderRadius: 11, fontSize: 16, minHeight: TOUCH_TARGET },
  toggle: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', minHeight: TOUCH_TARGET, gap: 10 },
  track: { width: 46, height: 26, borderRadius: 13, padding: 3, justifyContent: 'center' },
  thumb: { width: 20, height: 20, borderRadius: 10, alignItems: 'center', justifyContent: 'center' },
});
