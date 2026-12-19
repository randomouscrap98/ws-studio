import React, { useCallback, useEffect, useMemo, useState } from "react";
import Path from "path";
import ThemeProvider from "ui/theme/ThemeProvider";
import GlobalStyle from "ui/globalStyle";
import { PreferencesWrapper } from "ui/preferences/Preferences";
import { FormField, FormRow } from "ui/form/layout/FormLayout";
import { TextField } from "ui/form/TextField";
import { Button } from "ui/buttons/Button";
import { DotsIcon, HelpIcon } from "ui/icons/Icons";
import { FixedSpacer } from "ui/spacing/Spacing";
import { AppSelect } from "ui/form/AppSelect";
import { OptionLabelWithInfo, Select } from "ui/form/Select";
import API from "renderer/lib/api";
import l10n from "shared/lib/lang/l10n";
import { SingleValue } from "react-select";
import { InputGroup, InputGroupAppend } from "ui/form/InputGroup";
import { CheckboxField } from "ui/form/CheckboxField";
import styled from "styled-components";
import { TrackerKeysPreview } from "components/music/tracker/keyboard/TrackerKeysPreview";
import { RelativePortal } from "ui/layout/RelativePortal";
import { MenuOverlay } from "ui/menu/Menu";
import { SYSTEM_DEFAULT_APP } from "consts";
import type {
  DoctorCheck,
  DoctorReport,
  DoctorStatus,
} from "lib/compiler/wsc/doctor";

interface Options {
  value: number;
  label: string;
}

// ZoomLevel scale := 1.2 ^ level
const zoomOptions: Options[] = [
  { value: -3.80178, label: `50%` },
  { value: -3, label: `58%` },
  { value: -2, label: `69%` },
  { value: -1, label: `83%` },
  { value: 0, label: `100%` },
  { value: 1, label: `120%` },
  { value: 2.2239, label: `150%` },
  { value: 3, label: `172%` },
  { value: 3.80178, label: `200%` },
];

const DOCTOR_STATUS_MARKERS: Record<DoctorStatus, string> = {
  ok: "✓",
  warn: "!",
  error: "✗",
  skipped: "–",
};

const DOCTOR_STATUS_COLORS: Partial<Record<DoctorStatus, string>> = {
  ok: "#2e9e44",
  warn: "#d9930d",
  error: "#d64545",
};

const DoctorCheckRow = styled.div`
  margin-bottom: 6px;
`;

const DoctorMarker = styled.span<{ $color?: string }>`
  color: ${(props) => props.$color ?? props.theme.colors.secondaryText};
  font-weight: bold;
  margin-right: 6px;
`;

const DoctorDetail = styled.div`
  color: ${(props) => props.theme.colors.secondaryText};
  font-size: 11px;
  margin-left: 20px;
  white-space: pre-wrap;
  word-break: break-all;
`;

const DoctorOverall = styled.div`
  font-weight: bold;
  margin-top: 8px;
`;

const doctorStatusRow = (status: DoctorStatus, text: string, key?: string) => (
  <DoctorCheckRow key={key}>
    <DoctorMarker $color={DOCTOR_STATUS_COLORS[status]}>
      {DOCTOR_STATUS_MARKERS[status]}
    </DoctorMarker>
    {text}
  </DoctorCheckRow>
);

const doctorCheckRow = (check: DoctorCheck) => (
  <DoctorCheckRow key={check.id}>
    <DoctorMarker $color={DOCTOR_STATUS_COLORS[check.status]}>
      {DOCTOR_STATUS_MARKERS[check.status]}
    </DoctorMarker>
    <strong>{check.label}:</strong> {check.message}
    {(check.details ?? []).map((detail) => (
      <DoctorDetail key={detail}>{detail}</DoctorDetail>
    ))}
  </DoctorCheckRow>
);

const StyledTrackerKeyHelpOverlay = styled.div`
  background: ${(props) => props.theme.colors.background};
  box-shadow: 0px 0px 30px 0px rgba(0, 0, 0, 0.4);
  border-radius: 4px;
  padding: 2px;
`;

const Preferences = () => {
  const pathError = "";
  const [tmpPath, setTmpPath] = useState<string>("");
  const [imageEditorPath, setImageEditorPath] = useState<string>("");
  const [musicEditorPath, setMusicEditorPath] = useState<string>("");
  const [emulatorPath, setEmulatorPath] = useState<string>("");
  const [mesenFullscreen, setMesenFullscreen] = useState<boolean>(false);
  const [mesenDownloadStatus, setMesenDownloadStatus] = useState<string>("");
  const [toolchainPath, setToolchainPath] = useState<string>("");
  const [doctorRunning, setDoctorRunning] = useState<boolean>(false);
  const [doctorReport, setDoctorReport] = useState<DoctorReport>();
  const [doctorError, setDoctorError] = useState<string>("");
  const [zoomLevel, setZoomLevel] = useState<number>(0);
  const [trackerKeyBindings, setTrackerKeyBindings] = useState<number>(0);
  const [showTrackerKeyHelp, setShowTrackerKeyHelp] = useState(false);

  const currentZoomValue = zoomOptions.find((o) => o.value === zoomLevel);

  useEffect(() => {
    async function fetchData() {
      setTmpPath(await API.paths.getTmpPath());
      setImageEditorPath(await API.settings.getString("imageEditorPath", ""));
      setMusicEditorPath(await API.settings.getString("musicEditorPath", ""));
      setEmulatorPath(await API.settings.getString("emulatorPath", ""));
      setMesenFullscreen((await API.settings.get("mesenFullscreen")) === true);
      setToolchainPath(
        await API.settings.getString("wonderfulToolchainPath", ""),
      );
      setZoomLevel(await API.settings.app.getUIScale());
      setTrackerKeyBindings(await API.settings.app.getTrackerKeyBindings());
    }
    fetchData();
  }, []);

  const trackerKeyBindingsOptions: Options[] = useMemo(
    () => [
      { value: 0, label: l10n("FIELD_UI_LINEAR") },
      { value: 1, label: l10n("FIELD_UI_PIANO") },
    ],
    [],
  );

  const trackerKeyBindingsOptionsInfo: string[] = useMemo(
    () => [l10n("FIELD_UI_LINEAR_INFO"), l10n("FIELD_UI_PIANO_INFO")],
    [],
  );

  const currentTrackerKeyBindings = trackerKeyBindingsOptions.find(
    (o) => o.value === trackerKeyBindings,
  );

  const onChangeTmpPath = (e: React.ChangeEvent<HTMLInputElement>) => {
    const newPath = e.currentTarget.value;
    setTmpPath(newPath);
    API.settings.set("tmpDir", newPath);
  };

  const onChangeToolchainPath = (e: React.ChangeEvent<HTMLInputElement>) => {
    const newPath = e.currentTarget.value;
    setToolchainPath(newPath);
    API.settings.set("wonderfulToolchainPath", newPath);
  };

  const onSelectToolchainFolder = async () => {
    const path = await API.dialog.chooseDirectory();
    if (path) {
      setToolchainPath(path);
      API.settings.set("wonderfulToolchainPath", path);
    }
  };

  const onChangeImageEditorPath = (path: string) => {
    setImageEditorPath(path);
    API.settings.set("imageEditorPath", path);
  };

  const onChangeMusicEditorPath = (path: string) => {
    setMusicEditorPath(path);
    API.settings.set("musicEditorPath", path);
  };

  const onChangeEmulatorPath = (path: string) => {
    setEmulatorPath(path);
    API.settings.set("emulatorPath", path);
  };

  const onChangeMesenFullscreen = (e: React.ChangeEvent<HTMLInputElement>) => {
    setMesenFullscreen(e.currentTarget.checked);
    API.settings.set("mesenFullscreen", e.currentTarget.checked);
  };

  const onDownloadMesen = async () => {
    setMesenDownloadStatus(l10n("FIELD_MESEN_DOWNLOADING"));
    const result = await API.mesen.download();
    if (result.status === "downloaded") {
      setMesenDownloadStatus(`Mesen 2.1.1 downloaded to ${result.path}`);
    } else if (result.status === "failed") {
      setMesenDownloadStatus(`Download failed: ${result.error}`);
    } else {
      setMesenDownloadStatus(l10n("FIELD_MESEN_DOWNLOAD_CANCELLED"));
    }
  };

  const onRunDoctor = async () => {
    setDoctorRunning(true);
    setDoctorReport(undefined);
    setDoctorError("");
    try {
      setDoctorReport(await API.wsc.runDoctor());
    } catch (e) {
      const message = e instanceof Error ? e.message : String(e);
      setDoctorError(
        message.replace(
          /^Error invoking remote method '[^']+': (Error: )?/,
          "",
        ),
      );
    } finally {
      setDoctorRunning(false);
    }
  };

  const onChangeZoomLevel = (zoomLevel: number) => {
    setZoomLevel(zoomLevel);
    API.settings.app.setUIScale(zoomLevel);
  };

  const onChangeTrackerKeyBindings = (trackerKeyBindings: number) => {
    setTrackerKeyBindings(trackerKeyBindings);
    API.settings.app.setTrackerKeyBindings(trackerKeyBindings);
  };

  const onSelectTmpFolder = async () => {
    const path = await API.dialog.chooseDirectory();
    if (path) {
      const newPath = Path.normalize(`${path}/`);
      setTmpPath(newPath);
      API.settings.set("tmpDir", newPath);
    }
  };

  const onRestoreDefaultTmpPath = async () => {
    API.settings.delete("tmpDir");
    setTmpPath(await API.paths.getTmpPath());
  };

  const onOpenTrackerKeyboardHelp = useCallback(() => {
    setShowTrackerKeyHelp(true);
  }, []);

  const onCloseTrackerKeyboardHelp = useCallback(() => {
    setShowTrackerKeyHelp(false);
  }, []);

  useEffect(() => {
    const onKeyDown = (e: KeyboardEvent) => {
      if (e.code === "Escape") {
        onCloseTrackerKeyboardHelp();
      }
    };
    window.addEventListener("keydown", onKeyDown);
    return () => {
      window.removeEventListener("keydown", onKeyDown);
    };
  }, [onCloseTrackerKeyboardHelp]);

  return (
    <ThemeProvider>
      <GlobalStyle />

      <PreferencesWrapper>
        <FormRow>
          <TextField
            name="path"
            label={l10n("FIELD_TMP_DIRECTORY")}
            errorLabel={pathError}
            value={tmpPath}
            onChange={onChangeTmpPath}
            additionalRight={
              <Button onClick={onSelectTmpFolder} type="button">
                <DotsIcon />
              </Button>
            }
            info={l10n("FIELD_TMP_DIRECTORY_INFO")}
          />
        </FormRow>
        <FormRow>
          <Button onClick={onRestoreDefaultTmpPath}>
            {l10n("FIELD_RESTORE_DEFAULT")}
          </Button>
        </FormRow>
        <FixedSpacer height={10} />
        <FormRow>
          <TextField
            name="wonderfulToolchainPath"
            label={l10n("FIELD_WONDERFUL_TOOLCHAIN_PATH")}
            value={toolchainPath}
            placeholder={l10n("FIELD_WONDERFUL_TOOLCHAIN_AUTO")}
            onChange={onChangeToolchainPath}
            additionalRight={
              <Button onClick={onSelectToolchainFolder} type="button">
                <DotsIcon />
              </Button>
            }
            info={l10n("FIELD_WONDERFUL_TOOLCHAIN_PATH_INFO")}
          />
        </FormRow>

        <FormRow>
          <FormField
            name="musicEditorPath"
            label={l10n("FIELD_DEFAULT_IMAGE_EDITOR")}
          >
            <AppSelect
              value={imageEditorPath}
              onChange={onChangeImageEditorPath}
            />
          </FormField>
          <FormField
            name="musicEditorPath"
            label={l10n("FIELD_DEFAULT_MUSIC_EDITOR")}
          >
            <AppSelect
              value={musicEditorPath}
              onChange={onChangeMusicEditorPath}
            />
          </FormField>
        </FormRow>

        <FixedSpacer height={10} />
        <FormRow>
          <FormField
            name="emulatorPath"
            label={l10n("FIELD_EMULATOR")}
            info={l10n("FIELD_EMULATOR_INFO")}
          >
            <AppSelect
              value={emulatorPath}
              onChange={onChangeEmulatorPath}
              presetOptions={[
                { value: "", label: l10n("FIELD_MESEN_AUTO_DETECT") },
                {
                  value: SYSTEM_DEFAULT_APP,
                  label: l10n("FIELD_MESEN_AUTO_DETECT"),
                },
              ]}
            />
          </FormField>
        </FormRow>
        <FormRow>
          <FormField name="mesenFullscreen">
            <CheckboxField
              name="mesenFullscreen"
              label={l10n("FIELD_MESEN_FULLSCREEN")}
              checked={mesenFullscreen}
              onChange={onChangeMesenFullscreen}
            />
          </FormField>
        </FormRow>
        <FormRow>
          <Button onClick={onDownloadMesen}>
            {l10n("FIELD_DOWNLOAD_MESEN")}
          </Button>
          {mesenDownloadStatus && <span>{mesenDownloadStatus}</span>}
        </FormRow>
        <FormRow>
          <Button onClick={onRunDoctor} disabled={doctorRunning}>
            {doctorRunning
              ? l10n("FIELD_DOCTOR_RUNNING")
              : l10n("FIELD_RUN_DOCTOR")}
          </Button>
        </FormRow>
        {(doctorReport || doctorError) && (
          <div>
            {doctorError && doctorStatusRow("error", doctorError)}
            {doctorReport && (
              <>
                {doctorReport.checks.map(doctorCheckRow)}
                <DoctorOverall>
                  <DoctorMarker
                    $color={DOCTOR_STATUS_COLORS[doctorReport.status]}
                  >
                    {DOCTOR_STATUS_MARKERS[doctorReport.status]}
                  </DoctorMarker>
                  {l10n("FIELD_DOCTOR_OVERALL")}: {doctorReport.status}
                </DoctorOverall>
              </>
            )}
          </div>
        )}
        <FixedSpacer height={10} />
        <FormRow>
          <FormField name="zoomLevel" label={l10n("FIELD_UI_ELEMENTS_SCALING")}>
            <Select
              value={currentZoomValue}
              options={zoomOptions}
              onChange={(newValue: SingleValue<Options>) => {
                if (newValue) {
                  onChangeZoomLevel(newValue.value);
                }
              }}
            />
          </FormField>
        </FormRow>
        <FixedSpacer height={10} />
        <FormRow>
          <FormField
            name="trackerKeyBindings"
            label={l10n("FIELD_UI_TRACKER_KEYBINDINGS")}
          >
            <InputGroup>
              <Select
                value={currentTrackerKeyBindings}
                options={trackerKeyBindingsOptions}
                onChange={(newValue: SingleValue<Options>) => {
                  if (newValue) {
                    onChangeTrackerKeyBindings(newValue.value);
                  }
                }}
                formatOptionLabel={(
                  option: Options,
                  { context }: { context: "menu" | "value" },
                ) => {
                  return (
                    <OptionLabelWithInfo
                      info={
                        context === "menu"
                          ? trackerKeyBindingsOptionsInfo[option.value]
                          : ""
                      }
                    >
                      {option.label}
                      {context === "value"
                        ? ` (${trackerKeyBindingsOptionsInfo[option.value]})`
                        : ""}
                    </OptionLabelWithInfo>
                  );
                }}
              />
              <InputGroupAppend>
                <Button onClick={onOpenTrackerKeyboardHelp}>
                  <HelpIcon />
                </Button>
                {showTrackerKeyHelp && (
                  <RelativePortal pin="bottom-right" offsetY={-55}>
                    <StyledTrackerKeyHelpOverlay
                      onClick={onCloseTrackerKeyboardHelp}
                    >
                      <MenuOverlay onClick={onCloseTrackerKeyboardHelp} />
                      <TrackerKeysPreview octaveOffset={0} />
                    </StyledTrackerKeyHelpOverlay>
                  </RelativePortal>
                )}
              </InputGroupAppend>
            </InputGroup>
          </FormField>
        </FormRow>
      </PreferencesWrapper>
    </ThemeProvider>
  );
};

export default Preferences;
