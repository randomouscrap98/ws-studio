import React, { memo, useMemo } from "react";
import { SingleValue } from "react-select";
import { ScreenModeSetting } from "shared/lib/resources/types";
import l10n from "shared/lib/lang/l10n";
import { Select, SelectCommonProps } from "ui/form/Select";

interface ScreenModeSelectProps extends SelectCommonProps {
  name: string;
  value?: ScreenModeSetting;
  onChange?: (newValue: ScreenModeSetting) => void;
}

interface ScreenModeOption {
  value: ScreenModeSetting;
  label: string;
}

const ScreenModeSelectComponent = ({
  name,
  value = "full",
  onChange,
}: ScreenModeSelectProps) => {
  const options: ScreenModeOption[] = useMemo(
    () => [
      { value: "full", label: l10n("SCREEN_MODE_FULL") },
      { value: "gb", label: l10n("SCREEN_MODE_GB") },
    ],
    [],
  );

  return (
    <Select
      name={name}
      value={options.find((option) => option.value === value)}
      options={options}
      onChange={(newValue: SingleValue<ScreenModeOption>) => {
        if (newValue) {
          onChange?.(newValue.value);
        }
      }}
    />
  );
};

export const ScreenModeSelect = memo<ScreenModeSelectProps>(
  ScreenModeSelectComponent,
);
