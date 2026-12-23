import {
  CskBurner,
  BurnError,
  FLASH_ADDR,
  FLASH_LIMITS,
  md5Bytes,
  toHex,
  formatSerialError,
} from './cskburn.js';

import {
  OPMODE,
  OPMODE_NAME,
  CTCSS_TONES,
  DCS_CODES,
  MAX_IMAGE_SIZE,
  TF_ALARM,
  SAMPLE_CHANNEL_LIST,
  compileChannelList,
  parseChannelListBin,
  parseChannelListHeader,
  exportChannelListHeader,
} from './chlist.js';

import {
  ZONE_ADDR,
  ZONE_REGION_SIZE,
  makeEmptyRegion,
  makeZoneChannel,
  zoneLabel,
  parseZoneRegion,
  buildZoneRegion,
} from './zones.js';

import {
  PclinkClient,
  RadioScreenRenderer,
  WebAudioPlayer,
} from './pclink.js';

// ---------------------------------------------------------------------------
// Default Manifest Fallback (used if ./firmware/manifest.json is unavailable)
// ---------------------------------------------------------------------------
const DEFAULT_MANIFEST = {
  version: 'Ultra 62',
  updated: null,
  burner: {
    file: 'burner_venus.bin',
    size: null,
    md5: null,
  },
  dsp: {
    file: 'dsp_firmware.bin',
    address: FLASH_ADDR.DSP,
    size: 466832,
    md5: null,
  },
  variants: [
    {
      id: 'full',
      name: 'Ultra 62 Full',
      badge: 'Recommended',
      tagline: 'All Modes + Digital Voice + TX',
      description:
        'FM, Band Scope, APRS RX/TX, P25 Phase 1 + Trunking + TX, D-STAR RX/TX, YSF DN/VW + TX, DMR Voice/TX, NXDN48 TX, TETRA, and M17.',
      file: 'ultra62-full.bin',
      address: FLASH_ADDR.FIRMWARE,
      size: null,
      md5: null,
    },
    {
      id: 'novoice',
      name: 'Ultra 62 No-Voice',
      badge: 'Patent-Free',
      tagline: 'All Modes without AMBE/IMBE Vocoders',
      description:
        'FM, Band Scope, APRS RX/TX, M17, TETRA, plus P25, D-STAR, YSF, DMR, and NXDN digital metadata without vocoder audio.',
      file: 'ultra62-novoice.bin',
      address: FLASH_ADDR.FIRMWARE,
      size: null,
      md5: null,
    },
  ],
};

// ---------------------------------------------------------------------------
// Application State
// ---------------------------------------------------------------------------
const CHLIST_STORAGE_KEY = 'ultra62.chlist.v1';
const SUPER62_WARNING = '<div class="inline-warn"><strong>This is a Super62 list.</strong> Channels can show the wrong mode or talkgroup. Check every channel before you flash it.</div>';
const BACKUP_DONE_KEY = 'ultra62.backupDone';

const RADIO_USB_FILTERS = Object.freeze([
  { usbVendorId: 0x1a86 }, // WCH CH340/CH341
  { usbVendorId: 0x10c4 }, // Silicon Labs CP210x
  { usbVendorId: 0x0403 }, // FTDI
  { usbVendorId: 0x067b }, // Prolific PL2303
]);

const state = {
  serialSupported: typeof navigator !== 'undefined' && 'serial' in navigator,
  activeTab: 'flash', // 'flash' | 'channels' | 'monitor'
  busy: false,
  showAllPorts: false,
  manifest: structuredClone(DEFAULT_MANIFEST),
  selectedVariant: 'full', // 'full' | 'novoice' | 'custom'
  customFirmware: null, // { name: string, bytes: Uint8Array } | null
  channelsFile: null, // { name: string, bytes: Uint8Array, hasValidMagic: boolean } | null
  restoreFile: null, // { name: string, bytes: Uint8Array } | null
  restoreSettingsFile: null, // { name: string, bytes: Uint8Array } | null
  lastBackupUrl: null,
  logLines: [],
};

const chState = {
  model: null,
  undoModel: null,
  compiledBytes: null,
  compileError: null,
  saveTimer: null,
};

const monitor = {
  client: null,
  renderer: null,
  audioPlayer: null,
  audioEnabled: false,
  connected: false,
  filter: 'calls', // 'calls' | 'all'
  feed: [], // { time: string, iso: string, kind: 'call'|'aprs'|'sds'|'raw', text: string, aprsSrc?: string }
  lastStatus: null,
  lastInfo: null,
  lastSettings: null,
  lastAprs: null,
  lastCallSig: '',
  lastSdsKey: '',
  hasFrame: false,
  hasPacket: false,
  watchdogTimer: null,
  watchdogMessage: '',
  watchdogRetries: 0,
  watchdogLastRetry: 0,
  snapshotPending: null,
  snapshotError: '',
  sideLatched: false,
  recording: false,
  recChunks: [],
  recSamples: 0,
  settingsTimers: new Map(),
  settingsRevision: null,
  settingsQueue: [],
  settingInFlight: null,
  settingAckTimer: null,
  settingsResyncPending: false,
  settingsResyncRequestInFlight: false,
  settingTokenNext: 1,
};

const MAX_FEED_ENTRIES = 500;

const MODE_LETTER_NAME = Object.freeze({
  F: 'FM',
  D: 'DMR',
  M: 'M17',
  T: 'TETRA',
  N: 'NXDN',
  P: 'P25',
  Y: 'YSF',
  S: 'D-STAR',
  G: 'PAGER',
  ' ': 'APRS',
});

function padChannelsTo64K(bytes) {
  if (bytes.length > FLASH_LIMITS.CHANNELS_MAX) {
    throw new BurnError(
      `Channel list is ${bytes.length.toLocaleString()} bytes (max ${FLASH_LIMITS.CHANNELS_MAX.toLocaleString()}).`,
      'TOO_LARGE'
    );
  }
  if (bytes.length === FLASH_LIMITS.CHANNELS_MAX) return new Uint8Array(bytes);
  const padded = new Uint8Array(FLASH_LIMITS.CHANNELS_MAX);
  padded.fill(0xFF);
  padded.set(bytes, 0);
  return padded;
}

// ---------------------------------------------------------------------------
// DOM References
// ---------------------------------------------------------------------------
const $ = (id) => document.getElementById(id);

const els = {
  // Navigation & Shared
  tabBtnFlash: $('tab-btn-flash'),
  tabBtnChannels: $('tab-btn-channels'),
  tabBtnMonitor: $('tab-btn-monitor'),
  tabMonitorDot: $('tab-monitor-dot'),
  panelFlash: $('panel-flash'),
  panelChannels: $('panel-channels'),
  panelMonitor: $('panel-monitor'),
  browserBanner: $('browser-banner'),

  flashSerialLock: $('flash-serial-lock'),
  btnFlashDisconnectMonitor: $('btn-flash-disconnect-monitor'),
  chSerialLock: $('ch-serial-lock'),
  btnChDisconnectMonitor: $('btn-ch-disconnect-monitor'),

  // Tab 1: Flash Radio
  btnBackup: $('btn-backup'),
  btnBackupCal: $('btn-backup-cal'),
  btnBackupSettings: $('btn-backup-settings'),
  btnRestore: $('btn-restore'),
  btnRestoreSettings: $('btn-restore-settings'),
  btnFlash: $('btn-flash'),
  btnVerifyWrite: $('btn-verify-write'),

  manifestVersionBadge: $('manifest-version-badge'),
  manifestUpdatedMeta: $('manifest-updated-meta'),

  restoreFileInput: $('restore-file-input'),
  restoreFileMeta: $('restore-file-meta'),
  restoreSettingsInput: $('restore-settings-input'),
  restoreSettingsMeta: $('restore-settings-meta'),
  showAllPortsCheckboxes: Array.from(document.querySelectorAll('[data-show-all-ports]')),

  backupProgressBox: $('backup-progress-box'),
  backupStatusText: $('backup-status-text'),
  backupEtaText: $('backup-eta-text'),
  backupProgressBarWrap: $('backup-progress-bar-wrap'),
  backupProgressFill: $('backup-progress-fill'),
  backupBytesText: $('backup-bytes-text'),
  backupPctText: $('backup-pct-text'),
  backupResult: $('backup-result'),

  variantCards: Array.from(document.querySelectorAll('.variant-card')),
  variantRadios: Array.from(document.querySelectorAll('input[name="fw-variant"]')),
  customFwBox: $('custom-fw-box'),
  customFwInput: $('custom-fw-input'),
  customFwMeta: $('custom-fw-meta'),
  variantCustomMeta: $('variant-custom-meta'),

  chkIncludeDsp: $('chk-include-dsp'),
  dspHelperText: $('dsp-helper-text'),

  channelsDetails: $('channels-details'),
  channelsFileInput: $('channels-file-input'),
  channelsFileMeta: $('channels-file-meta'),
  btnClearChannels: $('btn-clear-channels'),

  flashPlanSummary: $('flash-plan-summary'),
  flashPhases: $('flash-phases'),
  flashProgressBox: $('flash-progress-box'),
  flashStatusText: $('flash-status-text'),
  flashEtaText: $('flash-eta-text'),
  flashProgressBarWrap: $('flash-progress-bar-wrap'),
  flashProgressFill: $('flash-progress-fill'),
  flashBytesText: $('flash-bytes-text'),
  flashPctText: $('flash-pct-text'),
  flashResult: $('flash-result'),

  logDetails: $('log-details'),
  logCount: $('log-count'),
  activityLog: $('activity-log'),
  btnCopyLog: $('btn-copy-log'),
  btnClearLog: $('btn-clear-log'),

  // Tab 2: Channel Editor
  btnChLoadSample: $('btn-ch-load-sample'),
  btnChReadRadio: $('btn-ch-read-radio'),
  chImportInput: $('ch-import-input'),
  btnChAdd: $('btn-ch-add'),
  chSortSelect: $('ch-sort-select'),
  btnChClear: $('btn-ch-clear'),
  chVhfPower: $('ch-vhf-power'),
  chUhfPower: $('ch-uhf-power'),
  btnChApplyBandPower: $('btn-ch-apply-band-power'),
  chSizeBadge: $('ch-size-badge'),
  chValidationError: $('ch-validation-error'),
  chSoftWarnings: $('ch-soft-warnings'),
  chTable: $('ch-table'),
  chTableBody: $('ch-table-body'),
  chEmptyState: $('ch-empty-state'),

  chContactsDetails: $('ch-contacts-details'),
  chContactsSummary: $('ch-contacts-summary'),
  btnAddP25Tg: $('btn-add-p25-tg'),
  p25TgBody: $('p25-tg-body'),
  btnAddDmrId: $('btn-add-dmr-id'),
  btnAddNxdnId: $('btn-add-nxdn-id'),
  dmrNxdnBody: $('dmr-nxdn-body'),
  btnAddTetraId: $('btn-add-tetra-id'),
  tetraIdBody: $('tetra-id-body'),

  btnChFlash: $('btn-ch-flash'),
  btnChDownloadBin: $('btn-ch-download-bin'),
  btnChDownloadH: $('btn-ch-download-h'),
  btnChExportCsv: $('btn-ch-export-csv'),
  btnChUseInFlash: $('btn-ch-use-in-flash'),

  chProgressBox: $('ch-progress-box'),
  chStatusText: $('ch-status-text'),
  chEtaText: $('ch-eta-text'),
  chProgressBarWrap: $('ch-progress-bar-wrap'),
  chProgressFill: $('ch-progress-fill'),
  chBytesText: $('ch-bytes-text'),
  chPctText: $('ch-pct-text'),
  chResult: $('ch-result'),

  // Tab 2: Zones (0x380000)
  btnZnReadRadio: $('btn-zn-read-radio'),
  znImportInput: $('zn-import-input'),
  znZoneSelect: $('zn-zone-select'),
  znZoneName: $('zn-zone-name'),
  btnZnClearZone: $('btn-zn-clear-zone'),
  znBadge: $('zn-badge'),
  znError: $('zn-error'),
  znTableBody: $('zn-table-body'),
  btnZnFlash: $('btn-zn-flash'),
  btnZnDownloadBin: $('btn-zn-download-bin'),
  znProgressBox: $('zn-progress-box'),
  znStatusText: $('zn-status-text'),
  znEtaText: $('zn-eta-text'),
  znProgressBarWrap: $('zn-progress-bar-wrap'),
  znProgressFill: $('zn-progress-fill'),
  znBytesText: $('zn-bytes-text'),
  znPctText: $('zn-pct-text'),
  znResult: $('zn-result'),

  // Tab 3: Live Monitor
  btnMonitorConnect: $('btn-monitor-connect'),
  btnMonitorAudio: $('btn-monitor-audio'),
  btnMonitorRec: $('btn-monitor-rec'),
  monitorVolume: $('monitor-volume'),
  monitorVerPill: $('monitor-ver-pill'),
  monitorBatPill: $('monitor-bat-pill'),
  monitorRtxPill: $('monitor-rtx-pill'),
  monitorUpdateBanner: $('monitor-update-banner'),
  monitorError: $('monitor-error'),

  btnMonitorPng: $('btn-monitor-png'),
  btnMonitorRefresh: $('btn-monitor-refresh'),
  monitorCanvas: $('monitor-canvas'),
  monitorCanvasOverlay: $('monitor-canvas-overlay'),
  monitorModeSwitcher: $('monitor-mode-switcher'),
  monitorKeypad: $('monitor-keypad'),

  monFreq: $('mon-freq'),
  monChannel: $('mon-channel'),
  monModeBadge: $('mon-mode-badge'),
  monRssiFill: $('mon-rssi-fill'),
  monRssiText: $('mon-rssi-text'),
  monAiStats: $('mon-ai-stats'),
  monCallBox: $('mon-call-box'),
  monMetaRow: $('mon-meta-row'),

  btnFeedCalls: $('btn-feed-calls'),
  btnFeedRaw: $('btn-feed-raw'),
  btnFeedSave: $('btn-feed-save'),
  btnFeedCsv: $('btn-feed-csv'),
  btnFeedClear: $('btn-feed-clear'),
  monitorFeed: $('monitor-feed'),

  monitorSettingsDetails: $('monitor-settings-details'),
  monitorSettingsStatus: $('monitor-settings-status'),
  monitorSettingsBody: $('monitor-settings-body'),
};

// ---------------------------------------------------------------------------
// Formatting Helpers
// ---------------------------------------------------------------------------
function formatBytes(bytes) {
  if (bytes >= 1048576) return `${(bytes / 1048576).toFixed(2)} MB`;
  if (bytes >= 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${bytes} B`;
}

function formatAddr(addr) {
  return `0x${addr.toString(16).toUpperCase().padStart(6, '0')}`;
}

function formatDuration(seconds) {
  if (!Number.isFinite(seconds) || seconds < 0) return '';
  const s = Math.ceil(seconds);
  if (s < 60) return `~${s}s left`;
  const m = Math.floor(s / 60);
  const rem = s % 60;
  return `~${m}m ${String(rem).padStart(2, '0')}s left`;
}

function todayDateStamp() {
  const d = new Date();
  const y = d.getFullYear();
  const m = String(d.getMonth() + 1).padStart(2, '0');
  const day = String(d.getDate()).padStart(2, '0');
  return `${y}-${m}-${day}`;
}

function nowTimeStamp() {
  const now = new Date();
  return [now.getHours(), now.getMinutes(), now.getSeconds()]
    .map((n) => String(n).padStart(2, '0'))
    .join(':');
}

function escapeHtml(str) {
  return String(str)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

function hasChannelListMagic(bytes) {
  if (!bytes || bytes.length < 4) return false;
  const isOchl =
    bytes[0] === 0x4f && // O
    bytes[1] === 0x43 && // C
    bytes[2] === 0x48 && // H
    bytes[3] === 0x4c;   // L
  const isChls =
    bytes[0] === 0x43 && // C
    bytes[1] === 0x48 && // H
    bytes[2] === 0x4c && // L
    bytes[3] === 0x53;   // S
  return isOchl || isChls;
}

function formatFreqMhz(hz) {
  if (!Number.isFinite(hz) || hz <= 0) return '';
  const s = (hz / 1e6).toFixed(6).replace(/0+$/, '');
  const [intPart, decPart = ''] = s.split('.');
  return `${intPart}.${decPart.padEnd(4, '0')}`;
}

function parseFreqMhz(text) {
  const clean = String(text ?? '').trim();
  if (!clean) return NaN;
  const val = Number(clean);
  if (!Number.isFinite(val) || val <= 0 || val > 4294) return NaN;
  return Math.round(val * 1e6);
}

function triggerBlobDownload(url, filename) {
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
}

function downloadBytes(bytes, filename, mime = 'application/octet-stream') {
  const blob = new Blob([bytes], { type: mime });
  const url = URL.createObjectURL(blob);
  triggerBlobDownload(url, filename);
  setTimeout(() => URL.revokeObjectURL(url), 4000);
}

async function requestRadioPort() {
  if (!navigator?.serial) {
    throw new Error('Web Serial API is not supported in this browser.');
  }
  if (state.showAllPorts) {
    return navigator.serial.requestPort();
  }
  return navigator.serial.requestPort({ filters: RADIO_USB_FILTERS });
}

function hasBackupDone() {
  try {
    return Boolean(window.localStorage.getItem(BACKUP_DONE_KEY));
  } catch (_) {
    return false;
  }
}

function markBackupDone() {
  try {
    window.localStorage.setItem(BACKUP_DONE_KEY, todayDateStamp());
  } catch (_) {
    // ignore storage restrictions
  }
}

function extractSemver(text) {
  const m = /(\d+)\.(\d+)\.(\d+)/.exec(String(text ?? ''));
  if (!m) return null;
  return [Number(m[1]), Number(m[2]), Number(m[3])];
}

function compareSemver(a, b) {
  for (let i = 0; i < 3; i++) {
    if (a[i] !== b[i]) return a[i] - b[i];
  }
  return 0;
}

// Received, 118-137 MHz as AM
function isInC62Band(hz) {
  return (hz >= 100000000 && hz <= 180000000) || (hz >= 200000000 && hz <= 600000000);
}

// Transmitted on: all of them but the airband
function isInC62TxBand(hz) {
  return isInC62Band(hz) && !(hz >= 117975000 && hz < 137000000);
}

// ---------------------------------------------------------------------------
// 3-Tab Navigation (supports #flash, #channels, #monitor)
// ---------------------------------------------------------------------------
const VALID_TABS = new Set(['flash', 'channels', 'monitor']);

function readTabFromHash() {
  const h = (window.location.hash || '').replace(/^#/, '').toLowerCase();
  if (h === 'zones') return 'channels';
  return VALID_TABS.has(h) ? h : 'flash';
}

function switchTab(tabId, updateHash = true) {
  const next = VALID_TABS.has(tabId) ? tabId : 'flash';
  state.activeTab = next;

  const tabs = [
    { id: 'flash', btn: els.tabBtnFlash, panel: els.panelFlash },
    { id: 'channels', btn: els.tabBtnChannels, panel: els.panelChannels },
    { id: 'monitor', btn: els.tabBtnMonitor, panel: els.panelMonitor },
  ];

  for (const t of tabs) {
    const active = t.id === next;
    t.btn.classList.toggle('active', active);
    t.btn.setAttribute('aria-selected', active ? 'true' : 'false');
    t.panel.classList.toggle('hidden', !active);
  }

  if (updateHash && window.location.hash !== `#${next}`) {
    try {
      window.history.replaceState(null, '', `#${next}`);
    } catch (_) {
      window.location.hash = `#${next}`;
    }
  }
}

// ---------------------------------------------------------------------------
// Activity Log (Tab 1)
// ---------------------------------------------------------------------------
function appendLog(message) {
  state.logLines.push(`[${nowTimeStamp()}] ${message}`);
  els.activityLog.textContent = state.logLines.join('\n');
  els.activityLog.scrollTop = els.activityLog.scrollHeight;
  const count = state.logLines.length;
  els.logCount.textContent = `${count} ${count === 1 ? 'entry' : 'entries'}`;
}

function clearLog() {
  state.logLines = [];
  els.activityLog.textContent = 'Log cleared.';
  els.logCount.textContent = '0 entries';
}

// ---------------------------------------------------------------------------
// Busy State & Serial Mutual Exclusion Lock
// ---------------------------------------------------------------------------
function setBusy(busy) {
  state.busy = busy;
  updateActionButtons();
}

function updateActionButtons() {
  const monitorOn = monitor.connected;
  const flashBlocked = !state.serialSupported || state.busy || monitorOn;

  // Show/hide serial lock banners in Flash & Channel Editor tabs
  els.flashSerialLock.classList.toggle('hidden', !monitorOn);
  els.chSerialLock.classList.toggle('hidden', !monitorOn);
  els.tabMonitorDot.classList.toggle('hidden', !monitorOn);

  // Tab 1 controls
  els.btnBackup.disabled = flashBlocked;
  if (els.btnBackupCal) els.btnBackupCal.disabled = flashBlocked;
  if (els.btnBackupSettings) els.btnBackupSettings.disabled = flashBlocked;
  els.btnFlash.disabled = flashBlocked;
  if (els.btnVerifyWrite) els.btnVerifyWrite.disabled = flashBlocked;
  els.btnRestore.disabled = flashBlocked || !state.restoreFile;
  if (els.btnRestoreSettings) els.btnRestoreSettings.disabled = flashBlocked || !state.restoreSettingsFile;

  for (const radio of els.variantRadios) {
    radio.disabled = state.busy;
  }
  els.chkIncludeDsp.disabled = state.busy || releaseRequiresDsp();
  els.customFwInput.disabled = state.busy;
  els.channelsFileInput.disabled = state.busy;
  els.restoreFileInput.disabled = state.busy;
  if (els.restoreSettingsInput) els.restoreSettingsInput.disabled = state.busy;

  // Tab 2 controls
  const hasValidBin = Boolean(chState.compiledBytes && !chState.compileError);
  els.btnChFlash.disabled = flashBlocked || !hasValidBin;
  if (els.btnChReadRadio) els.btnChReadRadio.disabled = flashBlocked;
  els.btnChDownloadBin.disabled = !hasValidBin;
  els.btnChDownloadH.disabled = !hasValidBin;
  if (els.btnChExportCsv) els.btnChExportCsv.disabled = !chState.model || chState.model.channels.length === 0;
  els.btnChUseInFlash.disabled = !hasValidBin;
  els.btnChLoadSample.disabled = state.busy;
  els.chImportInput.disabled = state.busy;
  els.btnChAdd.disabled = state.busy;
  if (els.chSortSelect) els.chSortSelect.disabled = state.busy;
  els.btnChClear.disabled = state.busy;
  if (els.btnChApplyBandPower) els.btnChApplyBandPower.disabled = state.busy;
  els.btnZnReadRadio.disabled = flashBlocked;
  els.btnZnFlash.disabled = flashBlocked;
  els.znImportInput.disabled = state.busy;

  // Tab 3 controls
  els.btnMonitorConnect.disabled = !state.serialSupported || state.busy;
}

window.addEventListener('beforeunload', (e) => {
  if (!state.busy) return;
  e.preventDefault();
  e.returnValue = '';
});

// ---------------------------------------------------------------------------
// Progress & Phase UI Helpers
// ---------------------------------------------------------------------------
function createProgressController(prefix) {
  const box = els[`${prefix}ProgressBox`];
  const statusEl = els[`${prefix}StatusText`];
  const etaEl = els[`${prefix}EtaText`];
  const barWrap = els[`${prefix}ProgressBarWrap`];
  const fillEl = els[`${prefix}ProgressFill`];
  const bytesEl = els[`${prefix}BytesText`];
  const pctEl = els[`${prefix}PctText`];

  let transferStartMs = 0;

  return {
    show(statusText) {
      box.classList.remove('hidden');
      fillEl.classList.remove('done', 'error');
      fillEl.style.width = '0%';
      barWrap.setAttribute('aria-valuenow', '0');
      statusEl.textContent = statusText;
      etaEl.textContent = '';
      bytesEl.textContent = '';
      pctEl.textContent = '0%';
      transferStartMs = 0;
    },
    startTimer() {
      transferStartMs = performance.now();
    },
    update({ status, current, total, showEta = true }) {
      if (status !== undefined) statusEl.textContent = status;
      const pct = total > 0 ? Math.min(100, Math.max(0, (current / total) * 100)) : 0;
      const pctRounded = Math.round(pct);
      fillEl.style.width = `${pct.toFixed(1)}%`;
      barWrap.setAttribute('aria-valuenow', String(pctRounded));
      pctEl.textContent = `${pctRounded}%`;
      if (total > 0) {
        bytesEl.textContent = `${formatBytes(current)} / ${formatBytes(total)}`;
      }
      if (showEta && transferStartMs > 0 && current > 4096 && current < total) {
        const elapsedSec = (performance.now() - transferStartMs) / 1000;
        const rate = current / elapsedSec;
        if (rate > 0) {
          etaEl.textContent = formatDuration((total - current) / rate);
        }
      } else if (current >= total && total > 0) {
        etaEl.textContent = '';
      }
    },
    complete(statusText) {
      fillEl.classList.add('done');
      fillEl.style.width = '100%';
      barWrap.setAttribute('aria-valuenow', '100');
      statusEl.textContent = statusText;
      etaEl.textContent = '';
      pctEl.textContent = '100%';
    },
    fail(statusText) {
      fillEl.classList.add('error');
      statusEl.textContent = statusText;
      etaEl.textContent = '';
    },
  };
}

const PHASE_ORDER = ['connect', 'burner', 'write', 'verify', 'done'];

function setFlashPhase(activePhase, isError = false) {
  els.flashPhases.classList.remove('hidden');
  const activeIdx = PHASE_ORDER.indexOf(activePhase);
  const items = els.flashPhases.querySelectorAll('li');
  items.forEach((li) => {
    const phase = li.dataset.phase;
    const idx = PHASE_ORDER.indexOf(phase);
    li.classList.remove('active', 'done', 'error');
    if (activePhase === 'done') {
      li.classList.add('done');
    } else if (idx < activeIdx) {
      li.classList.add('done');
    } else if (idx === activeIdx) {
      li.classList.add(isError ? 'error' : 'active');
    }
  });
}

function showResult(container, kind, html) {
  container.classList.remove('hidden', 'success', 'error');
  container.classList.add(kind);
  container.innerHTML = html;
}

function hideResult(container) {
  container.classList.add('hidden');
  container.classList.remove('success', 'error');
  container.innerHTML = '';
}

// ---------------------------------------------------------------------------
// Manifest Loading & Firmware Selection UI (Tab 1)
// ---------------------------------------------------------------------------
function getManifestVariant(id) {
  return state.manifest.variants.find((v) => v.id === id) || null;
}

async function loadManifest() {
  try {
    const res = await fetch('./firmware/manifest.json', { cache: 'no-cache' });
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    const data = await res.json();
    if (data && Array.isArray(data.variants)) {
      state.manifest = {
        ...DEFAULT_MANIFEST,
        ...data,
        burner: { ...DEFAULT_MANIFEST.burner, ...(data.burner || {}) },
        dsp: { ...DEFAULT_MANIFEST.dsp, ...(data.dsp || {}) },
      };
    }
  } catch (_) {
    // Graceful fallback to DEFAULT_MANIFEST
  }
  renderManifestMeta();
  updateFlashPlanSummary();
}

function renderManifestMeta() {
  if (els.manifestVersionBadge && state.manifest.version) {
    els.manifestVersionBadge.textContent = state.manifest.version;
  }
  if (els.manifestUpdatedMeta) {
    els.manifestUpdatedMeta.textContent = state.manifest.updated
      ? `Updated ${state.manifest.updated} \u00b7 `
      : '';
  }

  for (const id of ['full', 'novoice']) {
    const variant = getManifestVariant(id);
    if (!variant) continue;

    const nameEl = $(`variant-${id}-name`);
    const badgeEl = $(`variant-${id}-badge`);
    const taglineEl = $(`variant-${id}-tagline`);
    const descEl = $(`variant-${id}-desc`);
    const metaEl = $(`variant-${id}-meta`);

    if (nameEl && variant.name) nameEl.textContent = variant.name;
    if (badgeEl && variant.badge) badgeEl.textContent = variant.badge;
    if (taglineEl && variant.tagline) taglineEl.textContent = variant.tagline;
    if (descEl && variant.description) descEl.textContent = variant.description;
    if (metaEl) {
      const sizeStr = typeof variant.size === 'number' && variant.size > 0
        ? ` \u00b7 ${formatBytes(variant.size)}`
        : '';
      metaEl.textContent = `${variant.file}${sizeStr}`;
    }
  }

  const dsp = state.manifest.dsp;
  if (dsp && typeof dsp.size === 'number' && dsp.size > 0 && els.dspHelperText) {
    els.dspHelperText.textContent = `Includes ${dsp.file} (${formatBytes(dsp.size)}). Identical regions are automatically skipped via MD5 check — saving ~40 s on updates!`;
  }
  if (monitor.lastInfo) {
    updateMonitorVersionNotice(monitor.lastInfo.ver);
  }
}

function updateVariantSelectionUI() {
  for (const card of els.variantCards) {
    card.classList.toggle('selected', card.dataset.variant === state.selectedVariant);
  }
  els.customFwBox.classList.toggle('hidden', state.selectedVariant !== 'custom');
  updateFlashPlanSummary();
}

function updateFlashPlanSummary() {
  const parts = [];
  const required = releaseRequiresDsp();
  if (required) els.chkIncludeDsp.checked = true;
  els.chkIncludeDsp.disabled = state.busy || required;
  if (els.chkIncludeDsp.checked || required) {
    parts.push(`DSP Firmware (${formatAddr(FLASH_ADDR.DSP)})`);
  }
  if (state.channelsFile) {
    parts.push(`Channel List (${formatAddr(FLASH_ADDR.CHANNELS)})`);
  }

  if (state.selectedVariant === 'custom') {
    const label = state.customFirmware ? state.customFirmware.name : 'Custom .bin (pick a file above)';
    parts.push(`${label} (${formatAddr(FLASH_ADDR.FIRMWARE)})`);
  } else {
    const v = getManifestVariant(state.selectedVariant);
    parts.push(`${v ? v.name : state.selectedVariant} (${formatAddr(FLASH_ADDR.FIRMWARE)})`);
  }

  els.flashPlanSummary.textContent = `Will write: ${parts.join(' \u2192 ')}`;
}

function releaseRequiresDsp() {
  if (state.selectedVariant === 'custom') {
    const bytes = state.customFirmware?.bytes;
    if (bytes && isCombinedSize(bytes.length)) return true;
    if (!bytes || bytes.length !== FLASH_LIMITS.FULL_SIZE) return false;
    return Boolean(getManifestVariant(state.manifest.full_image?.variant)?.requires_dsp);
  }
  return Boolean(getManifestVariant(state.selectedVariant)?.requires_dsp);
}

// ---------------------------------------------------------------------------
// Remote Binary Fetcher (with optional manifest MD5 verification)
// ---------------------------------------------------------------------------
async function fetchFirmwareBinary(fileName, expectedMd5, friendlyLabel) {
  const url = `./firmware/${encodeURIComponent(fileName)}`;
  appendLog(`Downloading ${friendlyLabel} (${fileName})...`);
  let res;
  try {
    res = await fetch(url, { cache: 'no-cache' });
  } catch (_) {
    throw new BurnError(
      `Could not download ${friendlyLabel} (${fileName}). Check your internet connection and try again.`,
      'FETCH_FAILED'
    );
  }

  if (!res.ok) {
    throw new BurnError(
      `${friendlyLabel} (${fileName}) is not available on the server yet (HTTP ${res.status}).`,
      'FETCH_HTTP_ERROR'
    );
  }

  const bytes = new Uint8Array(await res.arrayBuffer());
  if (bytes.length === 0) {
    throw new BurnError(`${friendlyLabel} (${fileName}) is empty.`, 'EMPTY_BINARY');
  }

  if (expectedMd5 && typeof expectedMd5 === 'string') {
    const actualMd5 = toHex(md5Bytes(bytes));
    if (actualMd5 !== expectedMd5.toLowerCase()) {
      throw new BurnError(
        `Downloaded ${friendlyLabel} failed integrity check (expected ${expectedMd5.toLowerCase()}, got ${actualMd5}). Please refresh the page and try again.`,
        'DOWNLOAD_MD5_MISMATCH'
      );
    }
  }

  return bytes;
}

// ---------------------------------------------------------------------------
// File Input Handlers (Tab 1)
// ---------------------------------------------------------------------------
async function handleCustomFirmwareChange(e) {
  const file = e.target.files?.[0];
  if (!file) {
    state.customFirmware = null;
    els.customFwMeta.textContent = 'No custom firmware selected';
    els.customFwMeta.className = 'file-meta';
    els.variantCustomMeta.textContent = 'Max 1,048,576 bytes, or 2 MB with the DSP';
    updateFlashPlanSummary();
    return;
  }

  if (file.size === 0 || (file.size > FLASH_LIMITS.FIRMWARE_MAX
      && file.size !== FLASH_LIMITS.FULL_SIZE && !isCombinedSize(file.size))) {
    state.customFirmware = null;
    els.customFwMeta.textContent = `Invalid size (${file.size.toLocaleString()} bytes) \u2014 must be 1 to ${FLASH_LIMITS.FIRMWARE_MAX.toLocaleString()} bytes, or up to ${COMBINED_MAX.toLocaleString()} for firmware and DSP in one file.`;
    els.customFwMeta.className = 'file-meta invalid';
    updateFlashPlanSummary();
    return;
  }

  const bytes = new Uint8Array(await file.arrayBuffer());
  if (bytes.length === FLASH_LIMITS.FULL_SIZE || isCombinedSize(bytes.length)) {
    try {
      splitImage(bytes);
    } catch (err) {
      state.customFirmware = null;
      els.customFwMeta.textContent = err.message;
      els.customFwMeta.className = 'file-meta invalid';
      updateFlashPlanSummary();
      return;
    }
  }
  state.customFirmware = { name: file.name, bytes };
  els.customFwMeta.textContent = `${file.name} (${formatBytes(bytes.length)}) \u2014 Ready`;
  els.customFwMeta.className = 'file-meta valid';
  els.variantCustomMeta.textContent = `${file.name} \u00b7 ${formatBytes(bytes.length)}`;
  updateFlashPlanSummary();
}

// A 4 MiB image is safe for ordinary firmware updates only when its release
// metadata identifies the exact application and DSP lengths and checksums.
function splitReleaseImage(bytes) {
  const image = state.manifest.full_image;
  const variant = image && getManifestVariant(image.variant);
  const dsp = state.manifest.dsp;
  if (!image || !variant || bytes.length !== FLASH_LIMITS.FULL_SIZE
      || bytes.length !== image.size
      || toHex(md5Bytes(bytes)) !== image.md5) {
    throw new BurnError('This 4 MB full image does not match this release. Only its own full image can be split safely: writing a dump of another radio would overwrite the factory calibration.', 'BAD_FULL_IMAGE');
  }
  function segment(addr, limit, meta) {
    if (!Number.isInteger(meta.size) || meta.size <= 0 || meta.size > limit) {
      throw new BurnError('Bad partition size in the manifest.', 'BAD_VARIANT');
    }
    const part = bytes.subarray(addr, addr + meta.size);
    if (toHex(md5Bytes(part)) !== meta.md5) {
      throw new BurnError('Checksum mismatch in a partition of the full image.', 'BAD_FULL_IMAGE');
    }
    return part;
  }
  return {
    app: segment(FLASH_ADDR.FIRMWARE, FLASH_LIMITS.FIRMWARE_MAX, variant),
    dsp: segment(FLASH_ADDR.DSP, FLASH_LIMITS.DSP_MAX, dsp),
  };
}

// Firmware and DSP firmware in one file, from the start of the flash to at
// most the end of the DSP's partition: what scripts/c62/nr_image.py makes. It
// has no release to be checked against, but its DSP part must start with this
// release's DSP program: a piece of a radio's dump does not.
const COMBINED_MAX = FLASH_ADDR.DSP + FLASH_LIMITS.DSP_MAX;

function isCombinedSize(size) {
  return size > FLASH_LIMITS.FIRMWARE_MAX && size <= COMBINED_MAX;
}

function splitCombinedImage(bytes) {
  const program = state.manifest.dsp;
  const dsp = bytes.subarray(FLASH_ADDR.DSP);
  if (!program || !Number.isInteger(program.size) || dsp.length < program.size
      || toHex(md5Bytes(dsp.subarray(0, program.size))) !== program.md5) {
    throw new BurnError('This file is larger than a firmware, and what follows is not the DSP firmware of Ultra 62. It was not made for this.', 'BAD_COMBINED');
  }
  // Without the padding up to the DSP's part, whole blocks
  let end = FLASH_LIMITS.FIRMWARE_MAX;
  while (end > 0 && bytes[end - 1] === 0xff) end--;
  end = Math.min((end + 0xfff) & ~0xfff, FLASH_LIMITS.FIRMWARE_MAX);
  // An Arm vector table: the stack in RAM, the reset vector in the flash
  const view = new DataView(bytes.buffer, bytes.byteOffset, 8);
  const reset = view.getUint32(4, true);
  if (end === 0 || (reset & 1) !== 1 || reset < 0x18000000 || reset >= 0x18100000) {
    throw new BurnError('This file does not start with a firmware.', 'BAD_COMBINED');
  }
  return { app: bytes.subarray(0, end), dsp };
}

function splitImage(bytes) {
  return isCombinedSize(bytes.length) ? splitCombinedImage(bytes) : splitReleaseImage(bytes);
}

// Both write and read-only verification use exactly the same partition plan.
async function buildFirmwareQueue() {
  const queue = [];
  const custom = state.selectedVariant === 'custom' ? state.customFirmware : null;
  if (state.selectedVariant === 'custom' && !custom) {
    throw new BurnError('No custom firmware selected.', 'BAD_VARIANT');
  }
  const full = custom && (custom.bytes.length === FLASH_LIMITS.FULL_SIZE
    || isCombinedSize(custom.bytes.length))
    ? splitImage(custom.bytes) : null;
  if (els.chkIncludeDsp.checked || releaseRequiresDsp()) {
    const dsp = state.manifest.dsp;
    const bytes = full ? full.dsp
      : await fetchFirmwareBinary(dsp.file, dsp.md5, 'DSP Firmware');
    if (bytes.length === 0 || bytes.length > FLASH_LIMITS.DSP_MAX) {
      throw new BurnError('Bad DSP firmware size.', 'TOO_LARGE');
    }
    queue.push({ label: 'DSP Firmware', addr: FLASH_ADDR.DSP, bytes });
  }
  if (state.channelsFile) {
    queue.push({
      label: `Channel List (${state.channelsFile.name})`,
      addr: FLASH_ADDR.CHANNELS,
      bytes: padChannelsTo64K(state.channelsFile.bytes),
    });
  }
  const variant = custom ? null : getManifestVariant(state.selectedVariant);
  if (!custom && !variant) {
    throw new BurnError('Selected firmware variant was not found in manifest.', 'BAD_VARIANT');
  }
  const label = custom ? `Custom Firmware (${custom.name})` : variant.name;
  const bytes = custom ? (full ? full.app : custom.bytes)
    : await fetchFirmwareBinary(variant.file, variant.md5, label);
  if (bytes.length === 0 || bytes.length > FLASH_LIMITS.FIRMWARE_MAX) {
    throw new BurnError(`${label} is ${bytes.length.toLocaleString()} bytes, exceeding the 1 MB firmware slot.`, 'FW_TOO_LARGE');
  }
  queue.push({ label, addr: FLASH_ADDR.FIRMWARE, bytes });
  return queue;
}

function setFlashTabChannelsBinary(name, bytes, sourceNote = '') {
  const validMagic = hasChannelListMagic(bytes);
  state.channelsFile = { name, bytes, hasValidMagic: validMagic };

  if (validMagic) {
    const suffix = sourceNote ? ` (${sourceNote})` : '';
    els.channelsFileMeta.textContent = `${name} (${formatBytes(bytes.length)}) \u2014 Valid channel list${suffix}`;
    els.channelsFileMeta.className = 'file-meta valid';
  } else {
    els.channelsFileMeta.textContent = `${name} (${formatBytes(bytes.length)}) \u2014 Note: no "OCHL" header detected; double-check this file`;
    els.channelsFileMeta.className = 'file-meta warn';
  }
  els.btnClearChannels.classList.remove('hidden');
  try {
    if (parseChannelListBin(bytes).super62) {
      els.channelsFileMeta.textContent = `${name} \u2014 Warning: this is a Super62 list. Channels can show the wrong mode or talkgroup.`;
      els.channelsFileMeta.className = 'file-meta warn';
    }
  } catch { /* not readable: the note above stands */ }
  updateFlashPlanSummary();
}

async function handleChannelsFileChange(e) {
  const file = e.target.files?.[0];
  if (!file) {
    clearChannelsFile();
    return;
  }

  if (file.size === 0 || file.size > FLASH_LIMITS.CHANNELS_MAX) {
    state.channelsFile = null;
    els.channelsFileMeta.textContent = `Invalid size (${file.size.toLocaleString()} bytes) \u2014 max is ${FLASH_LIMITS.CHANNELS_MAX.toLocaleString()} bytes (64 KB).`;
    els.channelsFileMeta.className = 'file-meta invalid';
    els.btnClearChannels.classList.remove('hidden');
    updateFlashPlanSummary();
    return;
  }

  const bytes = new Uint8Array(await file.arrayBuffer());
  setFlashTabChannelsBinary(file.name, bytes);
}

function clearChannelsFile() {
  state.channelsFile = null;
  els.channelsFileInput.value = '';
  els.channelsFileMeta.textContent = 'None selected (keeps existing channels)';
  els.channelsFileMeta.className = 'file-meta';
  els.btnClearChannels.classList.add('hidden');
  updateFlashPlanSummary();
}

async function handleRestoreFileChange(e) {
  const file = e.target.files?.[0];
  if (!file) {
    state.restoreFile = null;
    els.restoreFileMeta.textContent = 'No file selected';
    els.restoreFileMeta.className = 'file-meta';
    updateActionButtons();
    return;
  }

  if (file.size !== FLASH_LIMITS.FULL_SIZE) {
    state.restoreFile = null;
    els.restoreFileMeta.textContent = `Wrong size (${file.size.toLocaleString()} bytes) \u2014 backup must be exactly ${FLASH_LIMITS.FULL_SIZE.toLocaleString()} bytes (4 MB).`;
    els.restoreFileMeta.className = 'file-meta invalid';
    updateActionButtons();
    return;
  }

  const bytes = new Uint8Array(await file.arrayBuffer());
  state.restoreFile = { name: file.name, bytes };
  els.restoreFileMeta.textContent = `${file.name} (4.00 MB) \u2014 Ready to restore`;
  els.restoreFileMeta.className = 'file-meta valid';
  updateActionButtons();
}

async function handleRestoreSettingsFileChange(e) {
  const file = e.target.files?.[0];
  if (!file) {
    state.restoreSettingsFile = null;
    els.restoreSettingsMeta.textContent = 'No settings file selected';
    els.restoreSettingsMeta.className = 'file-meta';
    updateActionButtons();
    return;
  }

  if (file.size !== FLASH_LIMITS.SETTINGS_SIZE) {
    state.restoreSettingsFile = null;
    els.restoreSettingsMeta.textContent = `Wrong size (${file.size.toLocaleString()} bytes) \u2014 settings backup must be exactly ${FLASH_LIMITS.SETTINGS_SIZE.toLocaleString()} bytes (64 KB).`;
    els.restoreSettingsMeta.className = 'file-meta invalid';
    updateActionButtons();
    return;
  }

  const bytes = new Uint8Array(await file.arrayBuffer());
  const head4 = String.fromCharCode(bytes[0], bytes[1], bytes[2], bytes[3]);
  const looksLikeCalName = /calibrat/i.test(file.name);
  const isWrongMagic = head4 === 'OCHL' || head4 === 'CHLS' || head4 === 'OZCH' || head4 === 'OZNM';
  const allSame = bytes.every((b) => b === 0xFF) || bytes.every((b) => b === 0x00);
  if (looksLikeCalName || isWrongMagic || allSame) {
    state.restoreSettingsFile = null;
    els.restoreSettingsMeta.textContent = looksLikeCalName
      ? 'This looks like a factory calibration backup (0x3B0000), not a settings backup (0x2B0000).'
      : isWrongMagic
        ? `Wrong file type (${head4}) \u2014 this is a channel list or zones file, not a 64 KB settings backup.`
        : 'File is blank (all 0xFF or 0x00) and does not look like a valid settings backup.';
    els.restoreSettingsMeta.className = 'file-meta invalid';
    updateActionButtons();
    return;
  }

  state.restoreSettingsFile = { name: file.name, bytes };
  els.restoreSettingsMeta.textContent = `${file.name} (64.0 KB) \u2014 Ready to restore`;
  els.restoreSettingsMeta.className = 'file-meta valid';
  updateActionButtons();
}

// ---------------------------------------------------------------------------
// Backup (4 MB Full / 64 KB Calibration / 64 KB Settings) — Tab 1
// ---------------------------------------------------------------------------
async function runBackupRegion({ addr, size, label, filenamePrefix, markDone = false }) {
  if (!state.serialSupported || state.busy) return;
  if (monitor.connected) await disconnectMonitor();

  hideResult(els.backupResult);
  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.backupResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('backup');
  progress.show('Preparing RAM burner...');
  appendLog(`--- Starting ${label} (${formatAddr(addr)}, ${formatBytes(size)}) ---`);

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    progress.startTimer();
    const { data, md5 } = await burner.readAndVerify(addr, size, {
      onProgress: (read, total) => {
        progress.update({ status: `Reading ${label}...`, current: read, total, showEta: true });
      },
      onVerifyStart: () => {
        progress.update({
          status: `Verifying ${label} MD5 with radio hardware...`,
          current: size,
          total: size,
          showEta: false,
        });
      },
    });

    const filename = `${filenamePrefix}-${todayDateStamp()}.bin`;
    if (state.lastBackupUrl) URL.revokeObjectURL(state.lastBackupUrl);
    const blob = new Blob([data], { type: 'application/octet-stream' });
    state.lastBackupUrl = URL.createObjectURL(blob);
    triggerBlobDownload(state.lastBackupUrl, filename);
    if (markDone) markBackupDone();

    const endAddr = addr + size - 1;
    progress.complete(`${label} complete & verified!`);
    appendLog(`Saved ${label} as ${filename} (MD5: ${md5}).`);

    showResult(
      els.backupResult,
      'success',
      `
        <div class="result-title">${escapeHtml(label)} Complete &amp; MD5 Verified</div>
        <div>
          Saved as <code>${escapeHtml(filename)}</code> (${formatBytes(size)}). Keep it in a safe place!
          <br><strong>Next:</strong> Turn the radio OFF and re-enter Burn Mode before your next flash action.
        </div>
        <div class="result-hashes">MD5 (${formatAddr(addr)} &ndash; ${formatAddr(endAddr)}): ${escapeHtml(md5)}</div>
        <div class="result-actions">
          <button type="button" id="btn-redownload-backup" class="btn btn-secondary">Download Again</button>
        </div>
      `
    );

    const redownloadBtn = $('btn-redownload-backup');
    if (redownloadBtn) {
      redownloadBtn.addEventListener('click', () => {
        if (state.lastBackupUrl) triggerBlobDownload(state.lastBackupUrl, filename);
      });
    }
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    progress.fail(`${label} failed`);
    els.logDetails.open = true;
    showResult(
      els.backupResult,
      'error',
      `<div class="result-title">${escapeHtml(label)} Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

function runBackup() {
  return runBackupRegion({
    addr: FLASH_ADDR.FULL,
    size: FLASH_LIMITS.FULL_SIZE,
    label: '4 MB Radio Backup',
    filenamePrefix: 'c62-backup',
    markDone: true,
  });
}

function runQuickCalBackup() {
  return runBackupRegion({
    addr: FLASH_ADDR.CALIBRATION,
    size: FLASH_LIMITS.CALIBRATION_SIZE,
    label: 'Calibration Backup (64 KB)',
    filenamePrefix: 'c62-calibration',
    markDone: true,
  });
}

function runSettingsBackup() {
  return runBackupRegion({
    addr: FLASH_ADDR.SETTINGS,
    size: FLASH_LIMITS.SETTINGS_SIZE,
    label: 'Settings & M1-M200 Backup (64 KB)',
    filenamePrefix: 'c62-settings',
    markDone: false,
  });
}

// ---------------------------------------------------------------------------
// Restore (4 MB Full Write with Calibration Guard + 64 KB Settings) — Tab 1
// ---------------------------------------------------------------------------
async function runRestore() {
  if (!state.serialSupported || state.busy || !state.restoreFile) return;
  if (monitor.connected) await disconnectMonitor();

  const confirmed = window.confirm(
    `Restore "${state.restoreFile.name}" (4 MB) to your radio?\n\nThis overwrites flash memory (firmware, DSP, channels, settings). If calibration at 0x3B0000 differs from this radio, you will be prompted to preserve it. Make sure your radio is in Burn Mode.`
  );
  if (!confirmed) return;

  hideResult(els.backupResult);
  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.backupResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('backup');
  progress.show('Preparing RAM burner...');
  appendLog(`--- Starting 4 MB restore (${state.restoreFile.name}) ---`);

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    // WEB-10: Compare factory calibration MD5 at 0x3B0000..0x3C0000 before writing.
    // Never overwrite factory calibration silently; Cancel/Esc aborts safely.
    progress.update({ status: 'Checking factory calibration (0x3B0000)...', current: 0, total: 100, showEta: false });
    const fileBytes = state.restoreFile.bytes;
    const calAddr = FLASH_ADDR.CALIBRATION;
    const calSize = FLASH_LIMITS.CALIBRATION_SIZE;
    const radioCalMd5 = toHex(await burner.flashMd5(calAddr, calSize));
    const fileCalMd5 = toHex(md5Bytes(fileBytes.subarray(calAddr, calAddr + calSize)));

    const calMatches = radioCalMd5 === fileCalMd5;
    if (!calMatches) {
      appendLog(`Calibration MD5 differs at 0x3B0000 (radio ${radioCalMd5} vs file ${fileCalMd5}).`);
      const proceedPreserve = window.confirm(
        `Factory Calibration Mismatch (0x3B0000)!\n\nThis backup's calibration differs from the radio currently connected (likely backed up from a different C62 unit).\n\nClick OK to restore while PRESERVING this radio's factory calibration (writes 0x000000..0x3AFFFF and 0x3C0000..0x3FFFFF — recommended).\nClick Cancel to ABORT the restore safely.`
      );
      if (!proceedPreserve) {
        throw new BurnError('Restore aborted by user due to factory calibration mismatch at 0x3B0000.', 'ABORTED');
      }
    }

    progress.startTimer();
    const hashLines = [];
    // Always skip erasing/rewriting 0x3B0000..0x3BFFFF: either it differs (preserved)
    // or it is already byte-identical on this radio (no need to risk erasing calibration).
    appendLog(
      calMatches
        ? 'Calibration at 0x3B0000..0x3BFFFF already matches; skipping calibration sector erase.'
        : 'Preserving radio calibration at 0x3B0000..0x3BFFFF.'
    );
    const seg1 = fileBytes.subarray(0, calAddr);
    const seg2Addr = calAddr + calSize;
    const seg2 = fileBytes.subarray(seg2Addr);
    const totalBytes = seg1.length + seg2.length;

    const r1 = await burner.writeAndVerify(0, seg1, {
      onProgress: (sent) => {
        progress.update({ status: 'Restoring 0x000000..0x3AFFFF (calibration protected)...', current: sent, total: totalBytes, showEta: true });
      },
      onVerifyStart: () => {
        progress.update({ status: 'Verifying 0x000000..0x3AFFFF MD5...', current: seg1.length, total: totalBytes, showEta: false });
      },
    });
    hashLines.push(`0x000000 - 0x3AFFFF  MD5: ${r1.md5}`);

    const r2 = await burner.writeAndVerify(seg2Addr, seg2, {
      onProgress: (sent) => {
        progress.update({ status: 'Restoring 0x3C0000..0x3FFFFF...', current: seg1.length + sent, total: totalBytes, showEta: true });
      },
      onVerifyStart: () => {
        progress.update({ status: 'Verifying 0x3C0000..0x3FFFFF MD5...', current: totalBytes, total: totalBytes, showEta: false });
      },
    });
    hashLines.push(`0x3B0000 - 0x3BFFFF  ${calMatches ? 'UNCHANGED' : 'PRESERVED'} (MD5: ${radioCalMd5})`);
    hashLines.push(`0x3C0000 - 0x3FFFFF  MD5: ${r2.md5}`);

    progress.complete('Stock backup restored & verified!');
    appendLog('Restore complete.');
    showResult(
      els.backupResult,
      'success',
      `
        <div class="result-title">Backup Restored &amp; MD5 Verified</div>
        <div>Done! Turn your radio <strong>OFF</strong>, unplug the cable, and turn it back <strong>ON</strong>.</div>
        <div class="result-hashes">${escapeHtml(hashLines.join('\n'))}</div>
      `
    );
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    progress.fail('Restore failed');
    els.logDetails.open = true;
    showResult(
      els.backupResult,
      'error',
      `<div class="result-title">Restore Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

async function runSettingsRestore() {
  if (!state.serialSupported || state.busy || !state.restoreSettingsFile) return;
  if (monitor.connected) await disconnectMonitor();

  const confirmed = window.confirm(
    `Restore "${state.restoreSettingsFile.name}" (64 KB) to 0x2B0000?\n\nThis restores your saved settings and on-radio M1-M200 memory channels without touching firmware, channel list, or calibration. Make sure your radio is in Burn Mode.`
  );
  if (!confirmed) return;

  hideResult(els.backupResult);
  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.backupResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('backup');
  progress.show('Preparing RAM burner...');
  appendLog(`--- Restoring 64 KB settings (${state.restoreSettingsFile.name}) to 0x2B0000 ---`);

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    const radioCalMd5 = toHex(await burner.flashMd5(FLASH_ADDR.CALIBRATION, FLASH_LIMITS.CALIBRATION_SIZE));
    const fileMd5 = toHex(md5Bytes(state.restoreSettingsFile.bytes));
    if (fileMd5 === radioCalMd5) {
      throw new BurnError(
        'Selected file matches this radio\'s factory calibration (0x3B0000), not settings (0x2B0000). Refusing to write calibration into settings.',
        'WRONG_PARTITION'
      );
    }

    progress.startTimer();
    const { md5 } = await burner.writeAndVerify(FLASH_ADDR.SETTINGS, state.restoreSettingsFile.bytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Restoring Settings & M1-M200 (0x2B0000)...', current: sent, total, showEta: true });
      },
      onVerifyStart: () => {
        progress.update({
          status: 'Verifying Settings MD5...',
          current: FLASH_LIMITS.SETTINGS_SIZE,
          total: FLASH_LIMITS.SETTINGS_SIZE,
          showEta: false,
        });
      },
    });

    progress.complete('Settings restored & verified!');
    appendLog(`Settings restore complete (MD5: ${md5}).`);
    showResult(
      els.backupResult,
      'success',
      `
        <div class="result-title">Settings &amp; M1&ndash;M200 Restored &amp; Verified</div>
        <div>Turn your radio <strong>OFF</strong>, unplug the cable, and turn it back <strong>ON</strong>.</div>
        <div class="result-hashes">0x2B0000  settings (64.0 KB)  MD5: ${escapeHtml(md5)}</div>
      `
    );
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    progress.fail('Settings restore failed');
    els.logDetails.open = true;
    showResult(
      els.backupResult,
      'error',
      `<div class="result-title">Settings Restore Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

// ---------------------------------------------------------------------------
// Flash Ultra 62 Firmware (DSP -> Optional Channels -> Firmware last) — Tab 1
// ---------------------------------------------------------------------------
async function runFlash() {
  if (!state.serialSupported || state.busy) return;
  if (monitor.connected) await disconnectMonitor();

  hideResult(els.flashResult);

  if (state.selectedVariant === 'custom' && !state.customFirmware) {
    showResult(
      els.flashResult,
      'error',
      `<div class="result-title">No custom firmware selected</div><div>Please choose a local <code>.bin</code> firmware file (up to 1&nbsp;MB) first.</div>`
    );
    return;
  }

  // WEB-10: One-time backup reminder before flashing
  if (!hasBackupDone()) {
    const ok = window.confirm(
      `No radio backup has been saved in this browser yet.\n\nWe strongly recommend clicking "Back Up Radio (4 MB)" or "Quick Calibration Backup (64 KB)" in Step 2 first so your radio's unique factory calibration (0x3B0000) is safe.\n\nContinue flashing anyway?`
    );
    if (!ok) return;
  }

  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.flashResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('flash');
  let currentPhase = 'connect';
  setFlashPhase('connect');
  progress.show('Downloading firmware files...');
  appendLog('--- Starting Ultra 62 flash ---');

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    const writeQueue = await buildFirmwareQueue();

    currentPhase = 'connect';
    setFlashPhase('connect');
    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    currentPhase = 'burner';
    setFlashPhase('burner');
    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    const totalWriteBytes = writeQueue.reduce((sum, item) => sum + item.bytes.length, 0);
    let completedBytes = 0;
    const verifiedResults = [];

    progress.startTimer();
    for (const item of writeQueue) {
      // WEB-04: Pre-write MD5 check — skip regions already identical on flash
      const localMd5 = toHex(md5Bytes(item.bytes));
      let sameOnFlash = false;
      try {
        progress.update({
          status: `Checking ${item.label} (${formatAddr(item.addr)})...`,
          current: completedBytes,
          total: totalWriteBytes,
          showEta: false,
        });
        const radioMd5 = toHex(await burner.flashMd5(item.addr, item.bytes.length));
        if (radioMd5 === localMd5) {
          sameOnFlash = true;
        }
      } catch (_) {
        sameOnFlash = false;
      }

      if (sameOnFlash) {
        appendLog(`${item.label} (${formatAddr(item.addr)}) already up to date — skipped (MD5: ${localMd5}).`);
        completedBytes += item.bytes.length;
        progress.update({
          status: `${item.label}: Already up to date \u2014 skipped`,
          current: completedBytes,
          total: totalWriteBytes,
          showEta: false,
        });
        verifiedResults.push({ label: item.label, addr: item.addr, md5: localMd5, size: item.bytes.length, skipped: true });
        continue;
      }

      currentPhase = 'write';
      setFlashPhase('write');
      const { md5 } = await burner.writeAndVerify(item.addr, item.bytes, {
        onProgress: (sent) => {
          progress.update({
            status: `Writing ${item.label} (${formatAddr(item.addr)})...`,
            current: completedBytes + sent,
            total: totalWriteBytes,
            showEta: true,
          });
        },
        onVerifyStart: () => {
          currentPhase = 'verify';
          setFlashPhase('verify');
          progress.update({
            status: `Verifying ${item.label} MD5...`,
            current: completedBytes + item.bytes.length,
            total: totalWriteBytes,
            showEta: false,
          });
        },
      });
      completedBytes += item.bytes.length;
      verifiedResults.push({ label: item.label, addr: item.addr, md5, size: item.bytes.length, skipped: false });
    }

    currentPhase = 'done';
    setFlashPhase('done');
    progress.complete('All regions written & MD5 verified!');
    appendLog('Flash finished successfully!');

    const hashLines = verifiedResults
      .map((r) => `${formatAddr(r.addr)}  ${r.label} (${formatBytes(r.size)})  ${r.skipped ? 'Already up to date — skipped  ' : ''}MD5: ${r.md5}`)
      .join('\n');

    showResult(
      els.flashResult,
      'success',
      `
        <div class="result-title">Ultra 62 Flash Complete!</div>
        <div>
          <strong>Next step:</strong> Turn the radio <strong>OFF</strong>, unplug the cable, and turn it back <strong>ON</strong> &mdash;
          you should see the <strong>ULTRA 62</strong> splash screen!
        </div>
        <div class="result-hashes">${escapeHtml(hashLines)}</div>
      `
    );
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    setFlashPhase(currentPhase, true);
    progress.fail('Flashing stopped');
    els.logDetails.open = true;
    showResult(
      els.flashResult,
      'error',
      `<div class="result-title">Flashing Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

async function runVerifyWrite() {
  if (!state.serialSupported || state.busy) return;
  if (monitor.connected) await disconnectMonitor();

  hideResult(els.flashResult);
  if (state.selectedVariant === 'custom' && !state.customFirmware) {
    showResult(
      els.flashResult,
      'error',
      '<div class="result-title">No Custom Firmware Selected</div><div>Choose a local firmware file first: <code>.bin</code>.</div>'
    );
    return;
  }

  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.flashResult, 'error', `<div class="result-title">Could Not Select Port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  els.flashPhases.classList.add('hidden');
  const progress = createProgressController('flash');
  progress.show('Preparing read-only verification...');
  appendLog('--- Verifying the selected segments by reading, nothing is written ---');

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    const verifyQueue = await buildFirmwareQueue();

    progress.update({ status: 'Connecting to the radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    const totalBytes = verifyQueue.reduce((sum, item) => sum + item.bytes.length, 0);
    let completedBytes = 0;
    const hashLines = [];
    progress.startTimer();

    for (const item of verifyQueue) {
      const expectedMd5 = toHex(md5Bytes(item.bytes));
      const { md5 } = await burner.readAndVerify(item.addr, item.bytes.length, {
        onProgress: (read) => {
          progress.update({
            status: `Reading back: ${item.label} (${formatAddr(item.addr)})...`,
            current: completedBytes + read,
            total: totalBytes,
            showEta: true,
          });
        },
        onVerifyStart: () => {
          progress.update({
            status: `Comparing MD5: ${item.label}...`,
            current: completedBytes + item.bytes.length,
            total: totalBytes,
            showEta: false,
          });
        },
      });

      if (md5 !== expectedMd5) {
        throw new BurnError(
          `MD5 mismatch for ${item.label} at ${formatAddr(item.addr)}: expected ${expectedMd5}, the radio has ${md5}. Nothing was written.`,
          'VERIFY_MISMATCH'
        );
      }
      completedBytes += item.bytes.length;
      hashLines.push(`${formatAddr(item.addr)}  ${item.label} (${formatBytes(item.bytes.length)})  MD5: ${md5}`);
      appendLog(`${item.label}: matches the radio (MD5: ${md5}).`);
    }

    progress.complete('All selected segments match. Nothing was written.');
    showResult(
      els.flashResult,
      'success',
      `<div class="result-title">Verification Passed</div><div>Every selected segment was read back in full and its MD5 matches. Nothing was written.</div><div class="result-hashes">${escapeHtml(hashLines.join('\n'))}</div>`
    );
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`VERIFY ERROR: ${msg}`);
    progress.fail('Verification Failed');
    els.logDetails.open = true;
    showResult(
      els.flashResult,
      'error',
      `<div class="result-title">Verification Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

// ===========================================================================
// TAB 2: SIMPLE VISUAL CHANNEL EDITOR
// ===========================================================================

// Cached HTML options for FM RX/TX Tone selectors (Off + 50 CTCSS + 104 DCS N + 104 DCS I)
const TONE_OPTIONS_HTML = (() => {
  const parts = ['<option value="">Off</option>'];
  parts.push('<optgroup label="CTCSS (Hz)">');
  for (const tenths of CTCSS_TONES) {
    const label = `${Math.floor(tenths / 10)}.${tenths % 10}`;
    parts.push(`<option value="${label}">${label} Hz</option>`);
  }
  parts.push('</optgroup><optgroup label="DCS Normal">');
  for (const code of DCS_CODES) {
    parts.push(`<option value="D${code}N">D${code}N</option>`);
  }
  parts.push('</optgroup><optgroup label="DCS Inverted">');
  for (const code of DCS_CODES) {
    parts.push(`<option value="D${code}I">D${code}I</option>`);
  }
  parts.push('</optgroup>');
  return parts.join('');
})();

const CHANNEL_MODES = [
  { value: 'FM', label: 'FM' },
  { value: 'DMR', label: 'DMR' },
  { value: 'P25', label: 'P25' },
  { value: 'P25_SITE', label: 'P25 Site' },
  { value: 'YSF', label: 'YSF' },
  { value: 'DSTAR', label: 'D-STAR' },
  { value: 'TETRA', label: 'TETRA' },
  { value: 'NXDN', label: 'NXDN' },
  { value: 'M17', label: 'M17' },
];

const CHANNEL_POWERS = [
  [50, '5 W'], [60, '6 W'], [70, '7 W'],
  [80, '8 W'], [90, '9 W'], [100, '10 W'],
];

function requireChannelPower(value, context = 'Channel') {
  const n = Number(value);
  if (!CHANNEL_POWERS.some(([power]) => power === n)) {
    throw new Error(`${context}: power must be 5, 6, 7, 8, 9 or 10 W.`);
  }
  return n;
}

function createEmptyModel() {
  return {
    channels: [],
    dmrContacts: [],
    nxdnContacts: [],
    p25Tgs: [],
    p25Rids: [],
    p25Sites: [],
    tetraFilters: [],
    tetraIds: [],
    tetraLas: [],
    tetraRanges: [],
  };
}

function cloneChannelModel(src) {
  const base = createEmptyModel();
  if (!src) return base;
  const copy = {
    channels: (src.channels || []).map((ch, index) => ({
      name: String(ch.name ?? ''),
      mode: ch.mode ?? OPMODE.FM,
      rxHz: Number(ch.rxHz ?? 146520000),
      txHz: Number(ch.txHz ?? ch.rxHz ?? 146520000),
      bw: ch.bw ?? 25000,
      // Lists saved before there was a power per channel
      power: requireChannelPower(ch.power ?? 50, `Channel ${index + 1}`),
      rxOnly: Boolean(ch.rxOnly),
      rxTone: String(ch.rxTone ?? ''),
      txTone: String(ch.txTone ?? ''),
      dmrKey: String(ch.dmrKey ?? ''),
      dmrKeyId: ch.dmrKeyId ?? 1,
      dmrTg: Number(ch.dmrTg ?? 0),
      dmrCc: ch.dmrCc !== undefined && ch.dmrCc !== null && ch.dmrCc !== '' ? Number(ch.dmrCc) : null,
      dmrTs: Number(ch.dmrTs ?? 0),
      dmrPrivate: Boolean(ch.dmrPrivate),
      nxdnRan: ch.nxdnRan !== undefined && ch.nxdnRan !== null && ch.nxdnRan !== '' ? Number(ch.nxdnRan) : null,
      nxdnTg: Number(ch.nxdnTg ?? 0),
      nxdnLcn: Number(ch.nxdnLcn ?? 0),
      nac: ch.nac !== undefined && ch.nac !== null ? Number(ch.nac) : null,
      p25TxTg: Number(ch.p25TxTg ?? 0),
      p25Site: Boolean(ch.p25Site),
      siteIndex: ch.siteIndex ?? null,
      siteCcs: Array.isArray(ch.siteCcs)
        ? [...ch.siteCcs]
        : (ch.p25Site && src.p25Sites?.[ch.siteIndex]?.ccs
            ? [...src.p25Sites[ch.siteIndex].ccs]
            : []),
      dgId: Number(ch.dgId ?? 0),
      txDgId: Number(ch.txDgId ?? 0),
    })),
    dmrContacts: (src.dmrContacts || []).map((c) => ({
      id: Number(c.id),
      name: String(c.name ?? ''),
      private: Boolean(c.private),
      block: Boolean(c.block),
      priority: Number(c.priority ?? 0),
    })),
    nxdnContacts: (src.nxdnContacts || []).map((c) => ({ id: Number(c.id), name: String(c.name ?? '') })),
    p25Tgs: (src.p25Tgs || []).map((t) => ({
      tgid: Number(t.tgid),
      alias: String(t.alias ?? ''),
      allow: Boolean(t.allow),
      block: Boolean(t.block),
      save: Boolean(t.save),
      priority: Number(t.priority ?? 0),
      nac: Number(t.nac ?? 0),
      sysId: Number(t.sysId ?? 0),
    })),
    p25Rids: (src.p25Rids || []).map((r) => ({ rid: Number(r.rid), name: String(r.name ?? '') })),
    p25Sites: (src.p25Sites || []).map((s) => ({ name: String(s.name ?? ''), ccs: [...(s.ccs || [])] })),
    tetraFilters: (src.tetraFilters || []).map((f) => ({ id: f.id, name: String(f.name ?? '') })),
    tetraIds: (src.tetraIds || []).map((t) => ({
      ssi: Number(t.ssi),
      name: String(t.name ?? ''),
      mask: Number(t.mask ?? 0),
      priority: Number(t.priority ?? 0),
    })),
    tetraLas: (src.tetraLas || []).map((l) => ({ la: Number(l.la), name: String(l.name ?? '') })),
    tetraRanges: (src.tetraRanges || []).map((r) => ({ ...r })),
  };
  return copy;
}

function modelIsNonEmpty(m) {
  if (!m) return false;
  return (
    (m.channels?.length || 0) > 0 ||
    (m.dmrContacts?.length || 0) > 0 ||
    (m.nxdnContacts?.length || 0) > 0 ||
    (m.p25Tgs?.length || 0) > 0 ||
    (m.p25Rids?.length || 0) > 0 ||
    (m.tetraIds?.length || 0) > 0 ||
    (m.tetraFilters?.length || 0) > 0 ||
    (m.tetraLas?.length || 0) > 0 ||
    (m.tetraRanges?.length || 0) > 0
  );
}

function scheduleChannelModelSave() {
  if (chState.saveTimer) clearTimeout(chState.saveTimer);
  chState.saveTimer = setTimeout(() => {
    chState.saveTimer = null;
    try {
      window.localStorage.setItem(CHLIST_STORAGE_KEY, JSON.stringify(chState.model));
    } catch (_) {
      // Ignore quota / private browsing errors
    }
  }, 300);
}

function loadSavedChannelModel() {
  try {
    const raw = window.localStorage.getItem(CHLIST_STORAGE_KEY);
    if (!raw) return createEmptyModel();
    const parsed = JSON.parse(raw);
    if (parsed && Array.isArray(parsed.channels)) {
      return cloneChannelModel(parsed);
    }
  } catch (_) {
    // Corrupted or unavailable storage
  }
  return createEmptyModel();
}

function saveUndoSnapshot() {
  chState.undoModel = cloneChannelModel(chState.model);
}

function showChResultWithUndo(kind, html) {
  const undoBtn = chState.undoModel
    ? '<div class="result-actions"><button type="button" id="btn-ch-undo" class="btn btn-secondary btn-sm">Undo</button></div>'
    : '';
  showResult(els.chResult, kind, `${html}${undoBtn}`);
  const btn = $('btn-ch-undo');
  if (btn) {
    btn.addEventListener('click', () => {
      if (!chState.undoModel) return;
      chState.model = chState.undoModel;
      chState.undoModel = null;
      hideResult(els.chResult);
      renderAllChannelEditor();
    });
  }
}

const TX_CAPABLE_MODES = new Set(['FM', 'DMR', 'P25', 'YSF', 'NXDN', 'DSTAR']);

function getChannelModeKey(ch) {
  if (ch.mode === OPMODE.P25 && ch.p25Site) return 'P25_SITE';
  switch (ch.mode) {
    case OPMODE.FM: return 'FM';
    case OPMODE.DMR: return 'DMR';
    case OPMODE.P25: return 'P25';
    case OPMODE.YSF: return 'YSF';
    case OPMODE.DSTAR: return 'DSTAR';
    case OPMODE.TETRA: return 'TETRA';
    case OPMODE.NXDN: return 'NXDN';
    case OPMODE.M17: return 'M17';
    default: return 'FM';
  }
}

function applyModeToChannel(ch, modeKey) {
  const prevKey = getChannelModeKey(ch);
  const preserveRxOnly = TX_CAPABLE_MODES.has(prevKey) && TX_CAPABLE_MODES.has(modeKey);
  const prevRxOnly = Boolean(ch.rxOnly);

  delete ch._nacInvalid;
  delete ch._ccsInvalid;
  delete ch._dgIdInvalid;
  ch.p25Site = false;
  ch.siteIndex = null;

  switch (modeKey) {
    case 'FM':
      ch.mode = OPMODE.FM;
      ch.bw = 25000;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : false;
      if (!ch.txHz) ch.txHz = ch.rxHz;
      break;
    case 'DMR':
      ch.mode = OPMODE.DMR;
      ch.bw = 12500;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : false;
      ch.txHz = ch.rxHz;
      break;
    case 'P25':
      ch.mode = OPMODE.P25;
      ch.bw = 12500;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : true;
      if (!ch.txHz) ch.txHz = ch.rxHz;
      break;
    case 'P25_SITE':
      ch.mode = OPMODE.P25;
      ch.p25Site = true;
      ch.bw = 12500;
      ch.rxOnly = true;
      if (!Array.isArray(ch.siteCcs) || ch.siteCcs.length === 0) {
        const baseHz = Number.isInteger(ch.rxHz) && ch.rxHz > 0 ? ch.rxHz : 439125000;
        ch.siteCcs = [baseHz];
      }
      ch.rxHz = ch.siteCcs[0];
      ch.txHz = ch.siteCcs[0];
      break;
    case 'YSF':
      ch.mode = OPMODE.YSF;
      ch.bw = 12500;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : true;
      if (!ch.txHz) ch.txHz = ch.rxHz;
      ch.dgId = Number.isInteger(ch.dgId) ? ch.dgId : 0;
      ch.txDgId = Number.isInteger(ch.txDgId) ? ch.txDgId : 0;
      break;
    case 'DSTAR':
      ch.mode = OPMODE.DSTAR;
      ch.bw = 12500;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : false;
      if (!ch.txHz) ch.txHz = ch.rxHz;
      break;
    case 'TETRA':
      ch.mode = OPMODE.TETRA;
      ch.bw = 25000;
      ch.rxOnly = true;
      ch.txHz = ch.rxHz;
      break;
    case 'NXDN':
      ch.mode = OPMODE.NXDN;
      ch.bw = 12500;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : true;
      if (!ch.txHz) ch.txHz = ch.rxHz;
      break;
    case 'M17':
      ch.mode = OPMODE.M17;
      ch.bw = 25000;
      ch.rxOnly = true;
      ch.txHz = ch.rxHz;
      break;
    default:
      ch.mode = OPMODE.FM;
  }
}

function buildNormalizedChannelModel() {
  const m = chState.model;
  const p25Sites = [];
  const channels = [];

  for (let i = 0; i < m.channels.length; i++) {
    const ch = m.channels[i];
    const rowNum = i + 1;
    if (!isInC62Band(ch.rxHz)) {
      throw new Error(`Channel ${rowNum} (${ch.name || 'unnamed'}): RX ${formatFreqMhz(ch.rxHz)} MHz is outside the allowed bands 100-180 / 200-600 MHz`);
    }
    if (!isInC62Band(ch.txHz)) {
      throw new Error(`Channel ${rowNum} (${ch.name || 'unnamed'}): TX ${formatFreqMhz(ch.txHz)} MHz is outside the allowed bands 100-180 / 200-600 MHz`);
    }
    if (ch._nacInvalid) {
      throw new Error(`Channel ${rowNum} (${ch.name || 'unnamed'}): P25 NAC "${ch._nacInvalid}" must be hex 000 to FFF`);
    }
    if (ch._ccsInvalid) {
      throw new Error(`Channel ${rowNum} (${ch.name || 'unnamed'}): ${ch._ccsInvalid}`);
    }
    if (ch.mode === OPMODE.YSF && ch._dgIdInvalid) {
      throw new Error(`Channel ${rowNum} (${ch.name || 'unnamed'}): YSF DG-ID must be 0 to 99`);
    }

    const out = { ...ch };
    if (out.mode === OPMODE.P25 && out.p25Site) {
      const ccs = Array.isArray(out.siteCcs) && out.siteCcs.length > 0 ? out.siteCcs : [];
      if (ccs.length === 0) {
        throw new Error(`Channel ${rowNum} (${out.name || 'unnamed'}): P25 Site needs at least 1 control channel frequency`);
      }
      const badCc = ccs.find((hz) => !isInC62Band(hz));
      if (badCc !== undefined) {
        throw new Error(`Channel ${rowNum} (${out.name || 'unnamed'}): P25 control channel ${formatFreqMhz(badCc)} MHz is outside the allowed bands 100-180 / 200-600 MHz`);
      }
      const siteIdx = p25Sites.length;
      p25Sites.push({ name: out.name || `Site ${siteIdx + 1}`, ccs: [...ccs] });
      out.siteIndex = siteIdx;
      out.rxHz = ccs[0];
      out.txHz = ccs[0];
    } else {
      out.siteIndex = null;
    }
    channels.push(out);
  }

  return {
    channels,
    dmrContacts: m.dmrContacts,
    nxdnContacts: m.nxdnContacts,
    p25Tgs: m.p25Tgs,
    p25Rids: m.p25Rids,
    p25Sites,
    tetraFilters: m.tetraFilters,
    tetraIds: m.tetraIds,
    tetraLas: m.tetraLas,
    tetraRanges: m.tetraRanges,
  };
}

function computeChannelWarnings(model) {
  const warnings = [];
  const nameSeen = new Map();
  const freqSeen = new Map();
  let oobCount = 0;
  let longNameCount = 0;

  (model.channels || []).forEach((ch, idx) => {
    const num = idx + 1;
    const label = ch.name ? `"${ch.name}"` : `#${num}`;
    if (ch.name && ch.name.length > 12) {
      longNameCount++;
      if (longNameCount <= 3) {
        warnings.push(`Channel #${num} (${label}) is ${ch.name.length} chars — main screen shows 12 chars.`);
      }
    }
    if (Number.isInteger(ch.rxHz) && ch.rxHz > 0 && !isInC62Band(ch.rxHz)) {
      oobCount++;
      if (oobCount <= 3) {
        warnings.push(`Channel #${num} (${label}) RX ${formatFreqMhz(ch.rxHz)} MHz is outside the C62 receive bands (100–180 / 200–600 MHz).`);
      }
    }
    if (!ch.rxOnly && Number.isInteger(ch.txHz) && ch.txHz > 0 && ch.txHz !== ch.rxHz && !isInC62TxBand(ch.txHz)) {
      oobCount++;
      if (oobCount <= 3) {
        warnings.push(`Channel #${num} (${label}) TX ${formatFreqMhz(ch.txHz)} MHz is outside the C62 transmit bands (100–118 / 137–180 / 200–600 MHz).`);
      }
    }
    const normName = (ch.name || '').trim().toLowerCase();
    if (normName) {
      if (nameSeen.has(normName)) {
        warnings.push(`Duplicate channel name ${label} (rows #${nameSeen.get(normName)} and #${num}).`);
      } else {
        nameSeen.set(normName, num);
      }
    }
    if (Number.isInteger(ch.rxHz) && ch.rxHz > 0) {
      const fkey = `${ch.mode}:${ch.rxHz}`;
      if (freqSeen.has(fkey)) {
        warnings.push(`Duplicate ${OPMODE_NAME[ch.mode] || 'channel'} frequency ${formatFreqMhz(ch.rxHz)} MHz (rows #${freqSeen.get(fkey)} and #${num}).`);
      } else {
        freqSeen.set(fkey, num);
      }
    }
  });

  if (longNameCount > 3) warnings.push(`…plus ${longNameCount - 3} more channel names over 12 chars.`);
  if (oobCount > 3) warnings.push(`…plus ${oobCount - 3} more out-of-band frequencies.`);
  return warnings.slice(0, 8);
}

function updateChannelCompileStatus() {
  const count = chState.model.channels.length;
  const contactsCount =
    chState.model.p25Tgs.length +
    chState.model.dmrContacts.length +
    chState.model.nxdnContacts.length +
    chState.model.tetraIds.length;
  els.chContactsSummary.textContent = `${contactsCount} ${contactsCount === 1 ? 'entry' : 'entries'}`;

  scheduleChannelModelSave();

  try {
    const normalized = buildNormalizedChannelModel();
    const bytes = compileChannelList(normalized);
    chState.compiledBytes = bytes;
    chState.compileError = null;

    els.chSizeBadge.classList.remove('invalid');
    els.chSizeBadge.textContent = `${count} ${count === 1 ? 'channel' : 'channels'} \u00b7 ${formatBytes(bytes.length)} / ${Math.round(MAX_IMAGE_SIZE / 1024)} KB`;
    els.chValidationError.classList.add('hidden');
    els.chValidationError.textContent = '';
  } catch (err) {
    chState.compiledBytes = null;
    chState.compileError = err.message || String(err);

    els.chSizeBadge.classList.add('invalid');
    els.chSizeBadge.textContent = `${count} ${count === 1 ? 'channel' : 'channels'} \u00b7 Error`;
    els.chValidationError.textContent = chState.compileError;
    els.chValidationError.classList.remove('hidden');
  }

  // WEB-13: Soft non-blocking amber warnings
  if (els.chSoftWarnings) {
    const warns = computeChannelWarnings(chState.model);
    if (warns.length === 0) {
      els.chSoftWarnings.classList.add('hidden');
      els.chSoftWarnings.innerHTML = '';
    } else {
      els.chSoftWarnings.innerHTML = `<strong>Heads up (non-blocking):</strong><ul>${warns.map((w) => `<li>${escapeHtml(w)}</li>`).join('')}</ul>`;
      els.chSoftWarnings.classList.remove('hidden');
    }
  }

  updateActionButtons();
}

function renderChannelPowerSelect(ch) {
  const selected = requireChannelPower(ch.power, ch.name || 'Channel');
  const options = CHANNEL_POWERS.map(([value, label]) =>
    `<option value="${value}"${selected === value ? ' selected' : ''}>${label}</option>`).join('');
  return `<select class="ch-select" data-field="power" title="Transmit power">${options}</select>`;
}

function renderChannelTxCell(ch) {
  const modeKey = getChannelModeKey(ch);
  if (modeKey === 'FM') {
    const txVal = ch.rxOnly ? '' : formatFreqMhz(ch.txHz);
    return `<div class="details-inline"><input type="text" class="ch-input mono num-md" data-field="txMhz" value="${escapeHtml(txVal)}" placeholder="${ch.rxOnly ? 'RX Only' : 'Same as RX'}" ${ch.rxOnly ? 'disabled' : ''}>${renderChannelPowerSelect(ch)}</div>`;
  }
  if (modeKey === 'P25_SITE') {
    const n = Array.isArray(ch.siteCcs) ? ch.siteCcs.length : 0;
    return `<span class="tx-badge">Trunked (${n} CC${n === 1 ? '' : 's'})</span>`;
  }
  if (modeKey === 'P25' || modeKey === 'YSF' || modeKey === 'NXDN' || modeKey === 'DSTAR') {
    const txVal = ch.rxOnly ? '' : (ch.txHz && ch.txHz !== ch.rxHz ? formatFreqMhz(ch.txHz) : '');
    const badge = ch.rxOnly
      ? '<span class="tx-badge" data-tx-badge>RX Only</span>'
      : '<span class="tx-badge tx-on" data-tx-badge>TX</span>';
    return `<div class="details-inline">${badge}<input type="text" class="ch-input mono num-md" data-field="digitalTxMhz" value="${escapeHtml(txVal)}" placeholder="${ch.rxOnly ? 'RX Only' : 'Simplex'}" ${ch.rxOnly ? 'disabled' : ''} title="Optional TX split frequency in MHz (blank = same as RX)">${renderChannelPowerSelect(ch)}</div>`;
  }
  if (modeKey === 'DMR') {
    const badge = ch.rxOnly
      ? '<span class="tx-badge" data-tx-badge>RX Only</span>'
      : '<span class="tx-badge tx-on" data-tx-badge>TX Simplex</span>';
    return `<div class="details-inline">${badge}${renderChannelPowerSelect(ch)}</div>`;
  }
  return '<span class="tx-badge">RX Only</span>';
}

function renderChannelDetailsCell(ch) {
  const modeKey = getChannelModeKey(ch);

  if (modeKey === 'FM') {
    return `
      <div class="details-inline">
        <label class="details-field">
          <span>BW</span>
          <select class="ch-select" data-field="bw">
            <option value="12500"${ch.bw === 12500 ? ' selected' : ''}>12.5k</option>
            <option value="25000"${ch.bw !== 12500 ? ' selected' : ''}>25k</option>
          </select>
        </label>
        <label class="details-field">
          <span>RX</span>
          <select class="ch-select tone-select" data-field="rxTone">${TONE_OPTIONS_HTML}</select>
        </label>
        <label class="details-field">
          <span>TX</span>
          <select class="ch-select tone-select" data-field="txTone">${TONE_OPTIONS_HTML}</select>
        </label>
        <label class="inline-check">
          <input type="checkbox" data-field="fmRxOnly"${ch.rxOnly ? ' checked' : ''}>
          <span>RX Only</span>
        </label>
      </div>
    `;
  }

  if (modeKey === 'P25') {
    const nacStr = ch._nacInvalid ?? (ch.nac !== null && ch.nac !== undefined ? ch.nac.toString(16).toUpperCase().padStart(3, '0') : '');
    return `
      <div class="details-inline">
        <label class="details-field">
          <select class="ch-select" data-field="digitalTx">
            <option value="tx"${!ch.rxOnly ? ' selected' : ''}>TX</option>
            <option value="rx"${ch.rxOnly ? ' selected' : ''}>RX-Only</option>
          </select>
        </label>
        <label class="details-field">
          <span>NAC 0x</span>
          <input type="text" class="ch-input mono nac-input" data-field="nac" maxlength="5" value="${escapeHtml(nacStr)}" placeholder="Any">
        </label>
        <label class="details-field">
          <span>TX TG</span>
          <input type="number" class="ch-input mono num-md" data-field="p25TxTg" min="0" max="65535" value="${ch.p25TxTg > 0 ? ch.p25TxTg : ''}" placeholder="10">
        </label>
      </div>
    `;
  }

  if (modeKey === 'P25_SITE') {
    const ccsStr = (ch.siteCcs || []).map(formatFreqMhz).join(', ');
    return `
      <div class="details-inline">
        <label class="details-field" style="flex:1">
          <span>CCs</span>
          <input type="text" class="ch-input mono ccs-input" data-field="siteCcs" value="${escapeHtml(ccsStr)}" placeholder="439.1250, 439.1375">
        </label>
      </div>
    `;
  }

  if (modeKey === 'YSF') {
    const dgStr = Number.isInteger(ch.dgId) ? String(ch.dgId) : '0';
    const txDgStr = Number.isInteger(ch.txDgId) && ch.txDgId >= 1 && ch.txDgId <= 100 ? String(ch.txDgId - 1) : '';
    return `
      <div class="details-inline">
        <label class="details-field">
          <select class="ch-select" data-field="digitalTx">
            <option value="tx"${!ch.rxOnly ? ' selected' : ''}>TX</option>
            <option value="rx"${ch.rxOnly ? ' selected' : ''}>RX-Only</option>
          </select>
        </label>
        <label class="details-field" title="RX DG-ID filter (0 = Any)">
          <span>RX DG</span>
          <input type="number" class="ch-input mono num-sm" data-field="dgId" min="0" max="99" value="${escapeHtml(dgStr)}">
        </label>
        <label class="details-field" title="Per-channel TX DG-ID (0-99, blank = Settings)">
          <span>TX DG</span>
          <input type="number" class="ch-input mono num-sm" data-field="txDgId" min="0" max="99" value="${escapeHtml(txDgStr)}" placeholder="Auto">
        </label>
      </div>
    `;
  }

  if (modeKey === 'DMR') {
    const ccStr = ch.dmrCc !== null && ch.dmrCc !== undefined ? String(ch.dmrCc) : '';
    const tgStr = ch.dmrTg > 0 ? String(ch.dmrTg) : '';
    return `
      <div class="details-inline">
        <label class="details-field">
          <select class="ch-select" data-field="digitalTx">
            <option value="tx"${!ch.rxOnly ? ' selected' : ''}>TX</option>
            <option value="rx"${ch.rxOnly ? ' selected' : ''}>RX-Only</option>
          </select>
        </label>
        <label class="details-field" title="Per-channel TX Talkgroup (blank/0 = Settings)">
          <span>TG</span>
          <input type="number" class="ch-input mono num-md" data-field="dmrTg" min="0" max="16777215" value="${escapeHtml(tgStr)}" placeholder="Auto">
        </label>
        <label class="details-field" title="Color Code 0-15 (blank = Settings)">
          <span>CC</span>
          <input type="number" class="ch-input mono num-sm" data-field="dmrCc" min="0" max="15" value="${escapeHtml(ccStr)}" placeholder="Auto">
        </label>
        <label class="details-field" title="Timeslot (Auto/TS1/TS2)">
          <span>TS</span>
          <select class="ch-select" data-field="dmrTs">
            <option value="0"${!ch.dmrTs ? ' selected' : ''}>Auto</option>
            <option value="1"${ch.dmrTs === 1 ? ' selected' : ''}>TS1</option>
            <option value="2"${ch.dmrTs === 2 ? ' selected' : ''}>TS2</option>
          </select>
        </label>
        <label class="inline-check" title="Private call instead of group TG">
          <input type="checkbox" data-field="dmrPrivate"${ch.dmrPrivate ? ' checked' : ''}>
          <span>Priv</span>
        </label>
        <label class="details-field">
          <span>Key</span>
          <input type="text" class="ch-input mono key-input" data-field="dmrKey" maxlength="10" value="${escapeHtml(ch.dmrKey || '')}" placeholder="Opt hex">
        </label>
      </div>
    `;
  }

  if (modeKey === 'NXDN') {
    const ranStr = ch.nxdnRan !== null && ch.nxdnRan !== undefined ? String(ch.nxdnRan) : '';
    const tgStr = ch.nxdnTg > 0 ? String(ch.nxdnTg) : '';
    const lcnStr = ch.nxdnLcn > 0 ? String(ch.nxdnLcn) : '';
    return `
      <div class="details-inline">
        <label class="details-field">
          <select class="ch-select" data-field="digitalTx">
            <option value="tx"${!ch.rxOnly ? ' selected' : ''}>TX</option>
            <option value="rx"${ch.rxOnly ? ' selected' : ''}>RX-Only</option>
          </select>
        </label>
        <label class="details-field" title="Per-channel RAN 0-63 (blank = Settings)">
          <span>RAN</span>
          <input type="number" class="ch-input mono num-sm" data-field="nxdnRan" min="0" max="63" value="${escapeHtml(ranStr)}" placeholder="Auto">
        </label>
        <label class="details-field" title="Per-channel TX TG 1-65535 (blank/0 = Settings)">
          <span>TG</span>
          <input type="number" class="ch-input mono num-md" data-field="nxdnTg" min="0" max="65535" value="${escapeHtml(tgStr)}" placeholder="Auto">
        </label>
        <label class="details-field" title="Optional trunked LCN (1-65535)">
          <span>LCN</span>
          <input type="number" class="ch-input mono num-sm" data-field="nxdnLcn" min="0" max="65535" value="${escapeHtml(lcnStr)}" placeholder="0">
        </label>
      </div>
    `;
  }

  if (modeKey === 'DSTAR') {
    return `
      <div class="details-inline">
        <label class="details-field">
          <select class="ch-select" data-field="digitalTx">
            <option value="tx"${!ch.rxOnly ? ' selected' : ''}>TX</option>
            <option value="rx"${ch.rxOnly ? ' selected' : ''}>RX-Only</option>
          </select>
        </label>
      </div>
    `;
  }

  return '<span class="mono-muted">25 kHz</span>';
}

function renderChannelsTable() {
  const channels = chState.model.channels;
  els.chEmptyState.classList.toggle('hidden', channels.length > 0);
  els.chTable.classList.toggle('hidden', channels.length === 0);

  els.chTableBody.innerHTML = '';

  const modeOptsHtml = (selectedKey) =>
    CHANNEL_MODES.map((m) => `<option value="${m.value}"${m.value === selectedKey ? ' selected' : ''}>${m.label}</option>`).join('');

  channels.forEach((ch, idx) => {
    const modeKey = getChannelModeKey(ch);
    const tr = document.createElement('tr');
    tr.dataset.chIndex = String(idx);
    tr.innerHTML = `
      <td class="col-idx">${idx + 1}</td>
      <td class="col-name">
        <input type="text" class="ch-input" data-field="name" maxlength="16" value="${escapeHtml(ch.name)}" placeholder="Channel name">
      </td>
      <td class="col-mode">
        <select class="ch-select" data-field="mode">${modeOptsHtml(modeKey)}</select>
      </td>
      <td class="col-freq">
        <input type="text" class="ch-input mono" data-field="rxMhz" value="${escapeHtml(formatFreqMhz(ch.rxHz))}" placeholder="146.5200">
      </td>
      <td class="col-tx">${renderChannelTxCell(ch)}</td>
      <td class="col-details">${renderChannelDetailsCell(ch)}</td>
      <td class="col-actions">
        <div class="row-actions">
          <button type="button" class="btn-row-act" data-action="move-up" title="Move up" aria-label="Move channel ${idx + 1} up"${idx === 0 ? ' disabled' : ''}>&uarr;</button>
          <button type="button" class="btn-row-act" data-action="move-down" title="Move down" aria-label="Move channel ${idx + 1} down"${idx === channels.length - 1 ? ' disabled' : ''}>&darr;</button>
          <button type="button" class="btn-row-act" data-action="dup-ch" title="Duplicate channel" aria-label="Duplicate channel ${idx + 1}">&#x2398;</button>
          <button type="button" class="btn-row-del" data-action="delete-ch" title="Delete channel" aria-label="Delete channel ${idx + 1}">&times;</button>
        </div>
      </td>
    `;

    // Apply selected tone values for FM channels after DOM insertion
    if (modeKey === 'FM') {
      const rxToneSel = tr.querySelector('[data-field="rxTone"]');
      const txToneSel = tr.querySelector('[data-field="txTone"]');
      if (rxToneSel) rxToneSel.value = ch.rxTone || '';
      if (txToneSel) txToneSel.value = ch.txTone || '';
    }

    els.chTableBody.appendChild(tr);
  });

  updateChannelCompileStatus();
}

function handleChannelTableEvent(e) {
  const tr = e.target.closest('tr[data-ch-index]');
  if (!tr) return;
  const idx = Number(tr.dataset.chIndex);
  const ch = chState.model.channels[idx];
  if (!ch) return;

  const field = e.target.dataset.field;
  if (!field) return;

  if (field === 'name') {
    ch.name = e.target.value;
    updateChannelCompileStatus();
    return;
  }

  if (field === 'mode') {
    applyModeToChannel(ch, e.target.value);
    renderChannelsTable();
    return;
  }

  if (field === 'rxMhz') {
    const prevRx = ch.rxHz;
    const hz = parseFreqMhz(e.target.value);
    ch.rxHz = hz;

    if (Number.isInteger(hz)) {
      if (ch.mode === OPMODE.FM) {
        if (!ch.rxOnly && ch.txHz === prevRx) {
          ch.txHz = hz;
          const txInput = tr.querySelector('[data-field="txMhz"]');
          if (txInput) txInput.value = formatFreqMhz(hz);
        }
      } else if (ch.mode === OPMODE.P25 && ch.p25Site) {
        if (!Array.isArray(ch.siteCcs) || ch.siteCcs.length === 0) ch.siteCcs = [hz];
        else ch.siteCcs[0] = hz;
        delete ch._ccsInvalid;
        const ccsInput = tr.querySelector('[data-field="siteCcs"]');
        if (ccsInput) ccsInput.value = ch.siteCcs.map(formatFreqMhz).join(', ');
      } else if (ch.txHz === prevRx || !Number.isInteger(ch.txHz)) {
        ch.txHz = hz;
      }
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'txMhz') {
    const raw = e.target.value.trim();
    if (raw === '' || raw === '0') {
      ch.txHz = ch.rxHz;
      ch.rxOnly = true;
      const rxOnlyChk = tr.querySelector('[data-field="fmRxOnly"]');
      if (rxOnlyChk) rxOnlyChk.checked = true;
    } else {
      ch.txHz = parseFreqMhz(raw);
      ch.rxOnly = false;
      const rxOnlyChk = tr.querySelector('[data-field="fmRxOnly"]');
      if (rxOnlyChk) rxOnlyChk.checked = false;
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'fmRxOnly') {
    ch.rxOnly = Boolean(e.target.checked);
    const txInput = tr.querySelector('[data-field="txMhz"]');
    if (txInput) {
      txInput.disabled = ch.rxOnly;
      txInput.placeholder = ch.rxOnly ? 'RX Only' : 'Same as RX';
      if (ch.rxOnly) {
        txInput.value = '';
      } else {
        if (!Number.isInteger(ch.txHz) || ch.txHz <= 0) ch.txHz = ch.rxHz;
        txInput.value = formatFreqMhz(ch.txHz);
      }
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'bw') {
    ch.bw = Number(e.target.value);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'power') {
    ch.power = requireChannelPower(e.target.value, ch.name || 'Channel');
    updateChannelCompileStatus();
    return;
  }

  if (field === 'rxTone') {
    ch.rxTone = e.target.value;
    updateChannelCompileStatus();
    return;
  }

  if (field === 'txTone') {
    ch.txTone = e.target.value;
    updateChannelCompileStatus();
    return;
  }

  if (field === 'nac') {
    const raw = e.target.value.trim().replace(/^0x/i, '');
    if (!raw) {
      ch.nac = null;
      delete ch._nacInvalid;
    } else if (/^[0-9a-fA-F]{1,3}$/.test(raw)) {
      ch.nac = parseInt(raw, 16);
      delete ch._nacInvalid;
    } else {
      ch._nacInvalid = e.target.value.trim();
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'siteCcs') {
    const tokens = e.target.value
      .split(/[,\s]+/)
      .map((s) => s.trim())
      .filter(Boolean);
    if (tokens.length === 0) {
      ch.siteCcs = [];
      ch._ccsInvalid = 'enter 1 to 16 control channel frequencies (MHz)';
    } else if (tokens.length > 16) {
      ch._ccsInvalid = 'at most 16 control channel frequencies per P25 site';
    } else {
      const parsed = [];
      let bad = null;
      for (const tok of tokens) {
        const hz = parseFreqMhz(tok);
        if (!Number.isInteger(hz)) {
          bad = tok;
          break;
        }
        parsed.push(hz);
      }
      if (bad !== null) {
        ch._ccsInvalid = `invalid control channel frequency "${bad}"`;
      } else {
        delete ch._ccsInvalid;
        ch.siteCcs = parsed;
        ch.rxHz = parsed[0];
        ch.txHz = parsed[0];
        const rxInput = tr.querySelector('[data-field="rxMhz"]');
        if (rxInput) rxInput.value = formatFreqMhz(parsed[0]);
        const badge = tr.querySelector('.col-tx .tx-badge');
        if (badge) badge.textContent = `Trunked (${parsed.length} CC${parsed.length === 1 ? '' : 's'})`;
      }
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dgId') {
    const raw = e.target.value.trim();
    if (raw === '') {
      ch.dgId = 0;
      delete ch._dgIdInvalid;
    } else {
      const n = Number(raw);
      if (Number.isInteger(n) && n >= 0 && n <= 99) {
        ch.dgId = n;
        delete ch._dgIdInvalid;
      } else {
        ch._dgIdInvalid = true;
      }
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'digitalTxMhz') {
    const raw = e.target.value.trim();
    if (raw === '' || raw === '0') {
      ch.txHz = ch.rxHz;
    } else {
      ch.txHz = parseFreqMhz(raw);
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'txDgId') {
    const raw = e.target.value.trim();
    if (raw === '') {
      ch.txDgId = 0;
    } else {
      const n = Number(raw);
      ch.txDgId = Number.isInteger(n) && n >= 0 && n <= 99 ? n + 1 : 999;
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dmrTg') {
    const raw = e.target.value.trim();
    ch.dmrTg = raw === '' ? 0 : Number(raw);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dmrCc') {
    const raw = e.target.value.trim();
    ch.dmrCc = raw === '' ? null : Number(raw);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dmrTs') {
    ch.dmrTs = Number(e.target.value) || 0;
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dmrPrivate') {
    ch.dmrPrivate = Boolean(e.target.checked);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'nxdnRan') {
    const raw = e.target.value.trim();
    ch.nxdnRan = raw === '' ? null : Number(raw);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'p25TxTg') {
    const raw = e.target.value.trim();
    ch.p25TxTg = raw === '' ? 0 : Number(raw);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'nxdnTg') {
    const raw = e.target.value.trim();
    ch.nxdnTg = raw === '' ? 0 : Number(raw);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'nxdnLcn') {
    const raw = e.target.value.trim();
    ch.nxdnLcn = raw === '' ? 0 : Number(raw);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'digitalTx') {
    ch.rxOnly = e.target.value === 'rx';
    const badge = tr.querySelector('[data-tx-badge]');
    const modeKey = getChannelModeKey(ch);
    if (badge) {
      if (modeKey === 'DMR') {
        badge.textContent = ch.rxOnly ? 'RX Only' : 'TX Simplex';
      } else {
        badge.textContent = ch.rxOnly ? 'RX Only' : 'TX';
      }
      badge.classList.toggle('tx-on', !ch.rxOnly);
    }
    const splitInput = tr.querySelector('[data-field="digitalTxMhz"]');
    if (splitInput) {
      splitInput.disabled = ch.rxOnly;
      splitInput.placeholder = ch.rxOnly ? 'RX Only' : 'Simplex';
      if (ch.rxOnly) splitInput.value = '';
      else splitInput.value = ch.txHz && ch.txHz !== ch.rxHz ? formatFreqMhz(ch.txHz) : '';
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dmrKey') {
    ch.dmrKey = e.target.value.trim();
    updateChannelCompileStatus();
  }
}

function handleChannelTableClick(e) {
  const btn = e.target.closest('[data-action]');
  if (!btn) return;
  const tr = btn.closest('tr[data-ch-index]');
  if (!tr) return;
  const idx = Number(tr.dataset.chIndex);
  const channels = chState.model.channels;
  const action = btn.dataset.action;

  if (action === 'delete-ch') {
    saveUndoSnapshot();
    channels.splice(idx, 1);
    renderChannelsTable();
    showChResultWithUndo('success', '<div class="result-title">Channel deleted</div>');
  } else if (action === 'move-up' && idx > 0) {
    const tmp = channels[idx - 1];
    channels[idx - 1] = channels[idx];
    channels[idx] = tmp;
    renderChannelsTable();
  } else if (action === 'move-down' && idx < channels.length - 1) {
    const tmp = channels[idx + 1];
    channels[idx + 1] = channels[idx];
    channels[idx] = tmp;
    renderChannelsTable();
  } else if (action === 'dup-ch') {
    const copy = structuredClone(channels[idx]);
    if (copy.name && copy.name.length <= 14) copy.name = `${copy.name} 2`;
    channels.splice(idx + 1, 0, copy);
    renderChannelsTable();
  }
}

// --- Optional Contacts / Talkgroups Mini-Tables ---
function renderContactTables() {
  // 1. P25 Talkgroups
  els.p25TgBody.innerHTML = '';
  if (chState.model.p25Tgs.length === 0) {
    els.p25TgBody.innerHTML = '<tr><td colspan="6" class="mono-muted" style="text-align:center;padding:12px">No P25 talkgroups yet</td></tr>';
  } else {
    chState.model.p25Tgs.forEach((tg, i) => {
      const sysHex = tg.sysId ? tg.sysId.toString(16).toUpperCase().padStart(3, '0') : '';
      const tr = document.createElement('tr');
      tr.dataset.idx = String(i);
      tr.innerHTML = `
        <td><input type="number" class="ch-input mono" data-cfield="tgid" min="1" max="65535" value="${tg.tgid}"></td>
        <td><input type="text" class="ch-input" data-cfield="alias" maxlength="24" value="${escapeHtml(tg.alias)}" placeholder="Talkgroup name"></td>
        <td><input type="text" class="ch-input mono num-sm" data-cfield="sysId" maxlength="6" value="${escapeHtml(sysHex)}" placeholder="Any"></td>
        <td><input type="number" class="ch-input mono" data-cfield="priority" min="0" max="15" value="${tg.priority}" style="width:68px"></td>
        <td>
          <div class="flag-checks">
            <label class="inline-check"><input type="checkbox" data-cfield="allow"${tg.allow ? ' checked' : ''}>Allow</label>
            <label class="inline-check"><input type="checkbox" data-cfield="block"${tg.block ? ' checked' : ''}>Block</label>
            <label class="inline-check"><input type="checkbox" data-cfield="save"${tg.save ? ' checked' : ''}>Save</label>
          </div>
        </td>
        <td class="col-del"><button type="button" class="btn-row-del" data-cdel="p25tg" aria-label="Delete P25 talkgroup">&times;</button></td>
      `;
      els.p25TgBody.appendChild(tr);
    });
  }

  // 2. DMR + NXDN Contacts
  els.dmrNxdnBody.innerHTML = '';
  const combined = [
    ...chState.model.dmrContacts.map((c, idx) => ({ kind: 'dmr', idx, ...c })),
    ...chState.model.nxdnContacts.map((c, idx) => ({ kind: 'nxdn', idx, ...c })),
  ];
  if (combined.length === 0) {
    els.dmrNxdnBody.innerHTML = '<tr><td colspan="5" class="mono-muted" style="text-align:center;padding:12px">No DMR or NXDN contacts yet</td></tr>';
  } else {
    combined.forEach((row) => {
      const tr = document.createElement('tr');
      tr.dataset.kind = row.kind;
      tr.dataset.idx = String(row.idx);
      const flagsHtml = row.kind === 'dmr'
        ? `<div class="flag-checks">
            <label class="inline-check"><input type="checkbox" data-cfield="private"${row.private ? ' checked' : ''}>Priv</label>
            <label class="inline-check"><input type="checkbox" data-cfield="block"${row.block ? ' checked' : ''}>Block</label>
            <label class="details-field"><span>P</span><input type="number" class="ch-input mono num-sm" data-cfield="priority" min="0" max="15" value="${row.priority ?? 0}"></label>
          </div>`
        : '<span class="mono-muted">&mdash;</span>';
      tr.innerHTML = `
        <td><span class="tag ${row.kind === 'dmr' ? 'tag-accent' : 'tag-muted'}">${row.kind.toUpperCase()}</span></td>
        <td><input type="number" class="ch-input mono" data-cfield="id" min="1" max="${row.kind === 'dmr' ? 16777215 : 65535}" value="${row.id}"></td>
        <td><input type="text" class="ch-input" data-cfield="name" maxlength="24" value="${escapeHtml(row.name)}" placeholder="Contact name"></td>
        <td>${flagsHtml}</td>
        <td class="col-del"><button type="button" class="btn-row-del" data-cdel="dmrnxdn" aria-label="Delete contact">&times;</button></td>
      `;
      els.dmrNxdnBody.appendChild(tr);
    });
  }

  // 3. TETRA Talkgroups
  els.tetraIdBody.innerHTML = '';
  if (chState.model.tetraIds.length === 0) {
    els.tetraIdBody.innerHTML = '<tr><td colspan="5" class="mono-muted" style="text-align:center;padding:12px">No TETRA talkgroups yet</td></tr>';
  } else {
    chState.model.tetraIds.forEach((item, i) => {
      const isAlarm = Boolean((item.mask >>> 0) & TF_ALARM);
      const tr = document.createElement('tr');
      tr.dataset.idx = String(i);
      tr.innerHTML = `
        <td><input type="number" class="ch-input mono" data-cfield="ssi" min="0" max="16777215" value="${item.ssi}"></td>
        <td><input type="text" class="ch-input" data-cfield="name" maxlength="24" value="${escapeHtml(item.name)}" placeholder="Talkgroup name"></td>
        <td><input type="number" class="ch-input mono" data-cfield="priority" min="0" max="15" value="${item.priority}" style="width:68px"></td>
        <td><label class="inline-check"><input type="checkbox" data-cfield="alarm"${isAlarm ? ' checked' : ''}>Alarm</label></td>
        <td class="col-del"><button type="button" class="btn-row-del" data-cdel="tetraid" aria-label="Delete TETRA talkgroup">&times;</button></td>
      `;
      els.tetraIdBody.appendChild(tr);
    });
  }

  updateChannelCompileStatus();
}

function renderAllChannelEditor() {
  renderChannelsTable();
  renderContactTables();
}

function applyBandPowerToChannels() {
  if (!chState.model || !els.chVhfPower || !els.chUhfPower) return;

  let vhfPower;
  let uhfPower;
  try {
    vhfPower = requireChannelPower(els.chVhfPower.value, 'VHF');
    uhfPower = requireChannelPower(els.chUhfPower.value, 'UHF');
  } catch (err) {
    showResult(
      els.chResult,
      'error',
      `<div class="result-title">Could Not Apply Power</div><div>${escapeHtml(err.message || String(err))}</div>`
    );
    return;
  }

  saveUndoSnapshot();
  let vhfCount = 0;
  let uhfCount = 0;
  for (const ch of chState.model.channels) {
    const txHz = !ch.rxOnly && Number.isFinite(ch.txHz) && ch.txHz > 0 ? ch.txHz : ch.rxHz;
    if (txHz >= 100000000 && txHz <= 180000000) {
      ch.power = vhfPower;
      vhfCount++;
    } else if (txHz >= 200000000 && txHz <= 600000000) {
      ch.power = uhfPower;
      uhfCount++;
    }
  }

  renderChannelsTable();
  showChResultWithUndo(
    'success',
    `<div class="result-title">Band Power Applied</div><div>VHF: ${vhfPower / 10} W for ${vhfCount} channels; UHF: ${uhfPower / 10} W for ${uhfCount} channels.</div>`
  );
}

// --- RFC-4180 CSV Import & CHIRP CSV Export (WEB-12) ---
function parseCsvRfc4180(text) {
  const rows = [];
  let row = [];
  let field = '';
  let inQuotes = false;
  let i = 0;
  const src = String(text ?? '').replace(/^\uFEFF/, '');
  while (i < src.length) {
    const ch = src[i];
    if (inQuotes) {
      if (ch === '"') {
        if (src[i + 1] === '"') {
          field += '"';
          i += 2;
        } else {
          inQuotes = false;
          i++;
        }
      } else {
        field += ch;
        i++;
      }
    } else if (ch === '"') {
      inQuotes = true;
      i++;
    } else if (ch === ',') {
      row.push(field);
      field = '';
      i++;
    } else if (ch === '\r') {
      if (src[i + 1] === '\n') i++;
      row.push(field);
      rows.push(row);
      row = [];
      field = '';
      i++;
    } else if (ch === '\n') {
      row.push(field);
      rows.push(row);
      row = [];
      field = '';
      i++;
    } else {
      field += ch;
      i++;
    }
  }
  if (field.length > 0 || row.length > 0) {
    row.push(field);
    rows.push(row);
  }
  return rows.filter((r) => r.some((cell) => cell.trim() !== ''));
}

function csvCell(val) {
  const s = String(val ?? '');
  if (/[",\r\n]/.test(s)) return `"${s.replace(/"/g, '""')}"`;
  return s;
}

function sanitizeAscii(str, maxLen = 16) {
  return String(str ?? '')
    .replace(/[^\x20-\x7e]/g, '')
    .trim()
    .slice(0, maxLen);
}

function mapNearestCtcss(val) {
  const f = parseFloat(val);
  if (!Number.isFinite(f) || f <= 0) return '';
  const tenths = Math.round(f * 10);
  if (CTCSS_TONES.includes(tenths)) return `${Math.floor(tenths / 10)}.${tenths % 10}`;
  return '';
}

function mapDcsCode(codeStr, polChar) {
  const clean = String(codeStr ?? '').trim().padStart(3, '0');
  if (!DCS_CODES.includes(clean)) return '';
  return `D${clean}${String(polChar ?? 'N').toUpperCase() === 'R' ? 'I' : 'N'}`;
}

function importCsvText(text, filename) {
  const rows = parseCsvRfc4180(text);
  if (rows.length < 2) {
    throw new Error('CSV file has no data rows.');
  }
  const headers = rows[0].map((h) => h.trim().toLowerCase());
  const col = (...names) => {
    for (const n of names) {
      const idx = headers.indexOf(n);
      if (idx >= 0) return idx;
    }
    return -1;
  };

  // Detect CHIRP channel CSV vs RadioID/OpenGD77 DMR contacts CSV
  const freqIdx = col('frequency', 'rx frequency', 'rx_freq');
  const radioIdIdx = col('radio id', 'radio_id', 'dmr id', 'id');

  if (freqIdx >= 0) {
    const nameIdx = col('name', 'channel name', 'title');
    const duplexIdx = col('duplex');
    const offsetIdx = col('offset');
    const toneIdx = col('tone');
    const rToneIdx = col('rtonefreq', 'tx tone', 'ctcss');
    const cToneIdx = col('ctonefreq', 'rx tone');
    const dtcsIdx = col('dtcscode', 'dcs');
    const dtcsPolIdx = col('dtcspolarity');
    const modeIdx = col('mode');

    const imported = [];
    let skipped = 0;

    for (let r = 1; r < rows.length; r++) {
      const rec = rows[r];
      const rxHz = parseFreqMhz(rec[freqIdx]);
      if (!Number.isInteger(rxHz) || rxHz <= 0) {
        skipped++;
        continue;
      }
      const rawName = nameIdx >= 0 ? rec[nameIdx] : `CH ${r}`;
      const name = sanitizeAscii(rawName, 16) || `CH ${r}`;
      const rawMode = (modeIdx >= 0 ? rec[modeIdx] : 'FM').trim().toUpperCase();

      let mode = OPMODE.FM;
      let bw = 25000;
      if (rawMode === 'NFM' || rawMode === 'FMN') {
        mode = OPMODE.FM;
        bw = 12500;
      } else if (rawMode === 'FM' || rawMode === 'WFM' || rawMode === '' || rawMode === 'AUTO') {
        mode = OPMODE.FM;
        bw = 25000;
      } else if (rawMode === 'DMR') {
        mode = OPMODE.DMR;
        bw = 12500;
      } else if (rawMode === 'P25') {
        mode = OPMODE.P25;
        bw = 12500;
      } else if (rawMode === 'YSF' || rawMode === 'DN' || rawMode === 'C4FM') {
        mode = OPMODE.YSF;
        bw = 12500;
      } else if (rawMode === 'DSTAR' || rawMode === 'D-STAR' || rawMode === 'DV') {
        mode = OPMODE.DSTAR;
        bw = 12500;
      } else if (rawMode === 'NXDN') {
        mode = OPMODE.NXDN;
        bw = 12500;
      } else if (rawMode === 'M17') {
        mode = OPMODE.M17;
        bw = 25000;
      } else if (rawMode === 'TETRA') {
        mode = OPMODE.TETRA;
        bw = 25000;
      } else {
        skipped++;
        continue;
      }

      const dup = (duplexIdx >= 0 ? rec[duplexIdx] : '').trim().toLowerCase();
      const offMhz = offsetIdx >= 0 ? parseFloat(rec[offsetIdx]) : 0;
      let txHz = rxHz;
      let rxOnly = mode === OPMODE.TETRA || mode === OPMODE.M17;

      if (dup === 'off') {
        rxOnly = true;
      } else if (dup === '+' && Number.isFinite(offMhz)) {
        txHz = rxHz + Math.round(offMhz * 1e6);
      } else if (dup === '-' && Number.isFinite(offMhz)) {
        txHz = rxHz - Math.round(offMhz * 1e6);
      } else if (dup === 'split' && Number.isFinite(offMhz) && offMhz > 0) {
        txHz = Math.round(offMhz * 1e6);
      }
      if (txHz <= 0 || txHz >= 0x100000000) txHz = rxHz;

      let rxTone = '';
      let txTone = '';
      if (mode === OPMODE.FM && toneIdx >= 0) {
        const tm = (rec[toneIdx] || '').trim().toLowerCase();
        const rT = rToneIdx >= 0 ? mapNearestCtcss(rec[rToneIdx]) : '';
        const cT = cToneIdx >= 0 ? mapNearestCtcss(rec[cToneIdx]) : '';
        const pol = (dtcsPolIdx >= 0 ? rec[dtcsPolIdx] : 'NN').trim().toUpperCase().padEnd(2, 'N');
        const dTx = dtcsIdx >= 0 ? mapDcsCode(rec[dtcsIdx], pol[0]) : '';
        const dRx = dtcsIdx >= 0 ? mapDcsCode(rec[dtcsIdx], pol[1]) : '';
        if (tm === 'tone') {
          txTone = rT;
        } else if (tm === 'tsql') {
          rxTone = cT || rT;
          txTone = cT || rT;
        } else if (tm === 'dtcs') {
          rxTone = dRx;
          txTone = dTx;
        } else if (tm === 'cross') {
          txTone = rT || dTx;
          rxTone = cT || dRx;
        }
      }

      imported.push({
        name,
        mode,
        rxHz,
        txHz,
        bw,
        power: 50,
        rxOnly,
        rxTone,
        txTone,
        dmrKey: '',
        dmrKeyId: 1,
        dmrTg: 0,
        dmrCc: null,
        dmrTs: 0,
        dmrPrivate: false,
        nxdnRan: null,
        nxdnTg: 0,
        nxdnLcn: 0,
        nac: null,
        p25Site: false,
        siteIndex: null,
        siteCcs: [],
        dgId: 0,
        txDgId: 0,
      });
    }

    if (imported.length === 0) {
      throw new Error(`No valid channels found in ${filename} (${skipped} rows skipped).`);
    }

    // 64 KB compiled image guard
    const candidate = createEmptyModel();
    candidate.channels = imported;
    let truncated = 0;
    while (candidate.channels.length > 0) {
      try {
        compileChannelList(candidate);
        break;
      } catch (err) {
        if (/at most 65536/i.test(err.message)) {
          candidate.channels.pop();
          truncated++;
        } else {
          throw err;
        }
      }
    }

    saveUndoSnapshot();
    chState.model = cloneChannelModel(candidate);
    renderAllChannelEditor();
    const notes = [];
    if (skipped > 0) notes.push(`${skipped} unsupported/invalid rows skipped`);
    if (truncated > 0) notes.push(`${truncated} rows trimmed to fit 64 KB limit`);
    showChResultWithUndo(
      'success',
      `<div class="result-title">Imported CHIRP CSV (${escapeHtml(filename)})</div><div>Loaded <strong>${chState.model.channels.length}</strong> channels.${notes.length ? ` (${escapeHtml(notes.join('; '))})` : ''}</div>`
    );
    return;
  }

  if (radioIdIdx >= 0) {
    const callIdx = col('callsign', 'call');
    const nameIdx = col('first name', 'name', 'fname', 'nickname');
    const existingIds = new Set(chState.model.dmrContacts.map((c) => c.id));
    const added = [];
    let skipped = 0;
    let truncated = 0;

    for (let r = 1; r < rows.length; r++) {
      const rec = rows[r];
      const id = Number(String(rec[radioIdIdx] ?? '').trim());
      if (!Number.isInteger(id) || id < 1 || id >= 0x1000000 || existingIds.has(id)) {
        skipped++;
        continue;
      }
      const call = callIdx >= 0 ? sanitizeAscii(rec[callIdx], 12) : '';
      const fname = nameIdx >= 0 ? sanitizeAscii(rec[nameIdx], 14) : '';
      const label = sanitizeAscii(call && fname && !fname.toUpperCase().startsWith(call.toUpperCase()) ? `${call} ${fname}` : (call || fname), 20);
      if (!label) {
        skipped++;
        continue;
      }
      existingIds.add(id);
      added.push({ id, name: label, private: false, block: false, priority: 0 });
    }

    if (added.length === 0) {
      throw new Error(`No new DMR contacts found in ${filename} (${skipped} rows skipped/duplicate).`);
    }

    // 64 KB compiled image guard via binary search if full list exceeds limit
    const baseModel = cloneChannelModel(chState.model);
    let keep = added.length;
    const testWith = (n) => {
      const testM = cloneChannelModel(baseModel);
      testM.dmrContacts.push(...added.slice(0, n));
      compileChannelList(testM);
    };
    try {
      testWith(keep);
    } catch (err) {
      if (!/at most 65536/i.test(err.message)) throw err;
      let lo = 0;
      let hi = keep;
      while (lo < hi) {
        const mid = Math.ceil((lo + hi) / 2);
        try {
          testWith(mid);
          lo = mid;
        } catch (_) {
          hi = mid - 1;
        }
      }
      truncated = keep - lo;
      keep = lo;
    }

    saveUndoSnapshot();
    chState.model.dmrContacts.push(...added.slice(0, keep));
    els.chContactsDetails.open = true;
    renderAllChannelEditor();
    const notes = [];
    if (skipped > 0) notes.push(`${skipped} skipped/duplicate`);
    if (truncated > 0) notes.push(`${truncated} trimmed to fit 64 KB flash limit`);
    showChResultWithUndo(
      'success',
      `<div class="result-title">Imported DMR Contacts CSV (${escapeHtml(filename)})</div><div>Added <strong>${keep}</strong> DMR contacts.${notes.length ? ` (${escapeHtml(notes.join('; '))})` : ''}</div>`
    );
    return;
  }

  throw new Error('Unrecognized CSV format. Expected CHIRP channel CSV (Frequency column) or RadioID/OpenGD77 CSV (Radio ID column).');
}

function exportChirpCsv(model) {
  const header = 'Location,Name,Frequency,Duplex,Offset,Tone,rToneFreq,cToneFreq,DtcsCode,DtcsPolarity,Mode,TStep,Skip,Comment,URCALL,RPT1CALL,RPT2CALL,DVCODE';
  const lines = [header];
  (model.channels || []).forEach((ch, idx) => {
    const rxMhz = (ch.rxHz / 1e6).toFixed(6);
    let duplex = '';
    let offset = '0.000000';
    if (ch.rxOnly) {
      duplex = 'off';
    } else if (ch.txHz && ch.txHz !== ch.rxHz) {
      const diff = ch.txHz - ch.rxHz;
      if (Math.abs(diff) <= 50000000) {
        duplex = diff > 0 ? '+' : '-';
        offset = (Math.abs(diff) / 1e6).toFixed(6);
      } else {
        duplex = 'split';
        offset = (ch.txHz / 1e6).toFixed(6);
      }
    }

    let toneMode = '';
    let rTone = '88.5';
    let cTone = '88.5';
    let dtcsCode = '023';
    let dtcsPol = 'NN';
    if (ch.mode === OPMODE.FM) {
      const rxDcs = /^D(\d{3})([NI])$/.exec(ch.rxTone || '');
      const txDcs = /^D(\d{3})([NI])$/.exec(ch.txTone || '');
      if (rxDcs || txDcs) {
        toneMode = 'DTCS';
        dtcsCode = (txDcs || rxDcs)[1];
        dtcsPol = `${txDcs?.[2] === 'I' ? 'R' : 'N'}${rxDcs?.[2] === 'I' ? 'R' : 'N'}`;
      } else if (ch.rxTone && ch.txTone) {
        toneMode = ch.rxTone === ch.txTone ? 'TSQL' : 'Cross';
        rTone = ch.txTone;
        cTone = ch.rxTone;
      } else if (ch.txTone) {
        toneMode = 'Tone';
        rTone = ch.txTone;
      } else if (ch.rxTone) {
        toneMode = 'TSQL';
        cTone = ch.rxTone;
        rTone = ch.rxTone;
      }
    }

    let modeStr = 'FM';
    if (ch.mode === OPMODE.FM) modeStr = ch.bw === 12500 ? 'NFM' : 'FM';
    else modeStr = OPMODE_NAME[ch.mode] || 'FM';

    const row = [
      idx + 1,
      ch.name || '',
      rxMhz,
      duplex,
      offset,
      toneMode,
      rTone,
      cTone,
      dtcsCode,
      dtcsPol,
      modeStr,
      '12.50',
      '',
      '',
      '',
      '',
      '',
      '',
    ];
    lines.push(row.map(csvCell).join(','));
  });
  return `${lines.join('\r\n')}\r\n`;
}

async function handleChannelImport(e) {
  const file = e.target.files?.[0];
  e.target.value = '';
  if (!file) return;

  hideResult(els.chResult);
  try {
    const bytes = new Uint8Array(await file.arrayBuffer());
    const lowerName = file.name.toLowerCase();

    // CSV import (CHIRP channels or RadioID/OpenGD77 contacts)
    if (lowerName.endsWith('.csv')) {
      const text = new TextDecoder().decode(bytes);
      const firstLine = (text.split(/\r?\n/, 1)[0] || '').toLowerCase();
      const isChirpChannels = firstLine.includes('frequency');
      if (isChirpChannels && modelIsNonEmpty(chState.model)) {
        if (!window.confirm(`Importing "${file.name}" will replace the current channel list in the editor. Continue?`)) {
          return;
        }
      }
      importCsvText(text, file.name);
      return;
    }

    if (modelIsNonEmpty(chState.model)) {
      if (!window.confirm(`Importing "${file.name}" will replace the current channel list in the editor. Continue?`)) {
        return;
      }
    }

    let binSlice = bytes;
    let sourceLabel = file.name;

    // WEB-02: Support importing full 4 MB backup files by slicing 0x2C0000..0x2D0000
    if (bytes.length === FLASH_LIMITS.FULL_SIZE) {
      binSlice = bytes.subarray(FLASH_ADDR.CHANNELS, FLASH_ADDR.CHANNELS + FLASH_LIMITS.CHANNELS_MAX);
      if (!hasChannelListMagic(binSlice)) {
        throw new Error('This 4 MB backup does not contain a channel list at 0x2C0000 (slot is empty/erased).');
      }
      sourceLabel = `${file.name} (0x2C0000 slice)`;
    }

    const isOchlBin =
      (binSlice.length >= 4 &&
        binSlice[0] === 0x4f &&
        binSlice[1] === 0x43 &&
        binSlice[2] === 0x48 &&
        binSlice[3] === 0x4c) ||
      lowerName.endsWith('.bin');

    const parsed = isOchlBin
      ? parseChannelListBin(binSlice)
      : parseChannelListHeader(new TextDecoder().decode(binSlice));

    saveUndoSnapshot();
    chState.model = cloneChannelModel(parsed);
    renderAllChannelEditor();
    showChResultWithUndo(
      'success',
      `<div class="result-title">Imported ${escapeHtml(sourceLabel)}</div><div>Loaded <strong>${chState.model.channels.length}</strong> channels into the editor.</div>${parsed.super62 ? SUPER62_WARNING : ''}`
    );
  } catch (err) {
    showResult(
      els.chResult,
      'error',
      `<div class="result-title">Import Failed</div><div>${escapeHtml(err.message || String(err))}</div>`
    );
  }
}

// WEB-02: Read channel list directly from radio flash (0x2C0000)
async function runChannelListRead() {
  if (!state.serialSupported || state.busy) return;
  if (monitor.connected) await disconnectMonitor();

  if (modelIsNonEmpty(chState.model)) {
    if (!window.confirm('Reading from your radio will replace the current channel list in the editor. Continue?')) {
      return;
    }
  }

  hideResult(els.chResult);
  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.chResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('ch');
  progress.show('Preparing RAM burner...');
  appendLog('--- Reading Channel List (0x2C0000, 64 KB) from radio ---');

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    progress.startTimer();
    const { data, md5 } = await burner.readAndVerify(FLASH_ADDR.CHANNELS, FLASH_LIMITS.CHANNELS_MAX, {
      onProgress: (read, total) => {
        progress.update({ status: 'Reading Channel List (0x2C0000)...', current: read, total, showEta: true });
      },
      onVerifyStart: () => {
        progress.update({
          status: 'Verifying Channel List MD5...',
          current: FLASH_LIMITS.CHANNELS_MAX,
          total: FLASH_LIMITS.CHANNELS_MAX,
          showEta: false,
        });
      },
    });

    const isErased = data.every((b) => b === 0xff);
    if (isErased || !hasChannelListMagic(data)) {
      progress.fail('Channel list slot is empty');
      showResult(
        els.chResult,
        'error',
        `<div class="result-title">No Channel List Found on Radio</div><div>Flash slot <code>0x2C0000</code> is empty (no <code>OCHL</code> channel list flashed yet). Build your channels in this editor and click <strong>Flash Channel List to Radio</strong>.</div>`
      );
      return;
    }

    const parsed = parseChannelListBin(data);
    saveUndoSnapshot();
    chState.model = cloneChannelModel(parsed);
    renderAllChannelEditor();
    progress.complete('Channel list loaded from radio!');
    appendLog(`Loaded ${chState.model.channels.length} channels from 0x2C0000 (MD5: ${md5}).`);
    showChResultWithUndo(
      'success',
      `
        <div class="result-title">Loaded Channel List from Radio!</div>
        <div>Imported <strong>${chState.model.channels.length} channels</strong> from <code>0x2C0000</code>. Remember to re-enter Burn Mode before flashing your edits back.</div>
        ${parsed.super62 ? SUPER62_WARNING : ''}
      `
    );
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    progress.fail('Read from radio failed');
    showResult(
      els.chResult,
      'error',
      `<div class="result-title">Read from Radio Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

async function runChannelListFlash() {
  if (!state.serialSupported || state.busy || !chState.compiledBytes) return;
  if (monitor.connected) await disconnectMonitor();

  const chCount = chState.model.channels.length;
  const confirmMsg = chCount === 0
    ? 'Your channel list has 0 channels. Flashing erases the channel list partition at 0x2C0000 on the radio. Continue?'
    : `Flash ${chCount} channel${chCount === 1 ? '' : 's'} to 0x2C0000 on your radio? Make sure your radio is in Burn Mode.`;
  if (!window.confirm(confirmMsg)) return;

  hideResult(els.chResult);
  const bytesToFlash = padChannelsTo64K(chState.compiledBytes);

  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.chResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('ch');
  progress.show('Preparing RAM burner...');
  appendLog(`--- Flashing Channel List (${bytesToFlash.length} bytes) to 0x2C0000 ---`);

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    progress.startTimer();
    const { md5 } = await burner.writeAndVerify(FLASH_ADDR.CHANNELS, bytesToFlash, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Writing Channel List (0x2C0000)...', current: sent, total, showEta: true });
      },
      onVerifyStart: () => {
        progress.update({
          status: 'Verifying Channel List MD5...',
          current: bytesToFlash.length,
          total: bytesToFlash.length,
          showEta: false,
        });
      },
    });

    progress.complete('Channel list flashed & verified!');
    appendLog(`Channel list flash complete (MD5: ${md5}).`);
    showResult(
      els.chResult,
      'success',
      `
        <div class="result-title">Channel List Flashed &amp; MD5 Verified!</div>
        <div>
          Wrote <strong>${chState.model.channels.length} channels</strong> (${formatBytes(bytesToFlash.length)}) to <code>0x2C0000</code>.
          Your firmware and settings were left untouched!
          <br>Turn the radio <strong>OFF</strong>, unplug the cable, and turn it back <strong>ON</strong>.
        </div>
        <div class="result-hashes">0x2C0000  channels.bin (${formatBytes(bytesToFlash.length)})  MD5: ${escapeHtml(md5)}</div>
      `
    );
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    progress.fail('Channel list flash failed');
    showResult(
      els.chResult,
      'error',
      `<div class="result-title">Channel List Flash Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

// ===========================================================================
// TAB 2b: ZONES (radio memory channels, 20 x 100 at 0x380000, see zones.js)
// ===========================================================================
// ponytail: zones live only in memory (no localStorage); add if lost edits on reload bite.
const znState = { region: makeEmptyRegion(), zone: 0 };

const ZONE_MODES = [
  [OPMODE.FM, 'FM'], [OPMODE.DMR, 'DMR'], [OPMODE.M17, 'M17'], [OPMODE.TETRA, 'TETRA'],
  [OPMODE.NXDN, 'NXDN'], [OPMODE.P25, 'P25'], [OPMODE.YSF, 'YSF'], [OPMODE.DSTAR, 'D-STAR'],
];
const ZONE_POWERS = [
  [50, '5 W'], [60, '6 W'], [70, '7 W'],
  [80, '8 W'], [90, '9 W'], [100, '10 W'],
];

const zoneUsed = (z) => znState.region.zones[z].slots.filter(Boolean).length;

function zoneOpts(list, selected) {
  const opts = list.some(([v]) => v === selected) ? list : [...list, [selected, String(selected / 10) + ' W']];
  return opts.map(([v, l]) => `<option value="${v}"${v === selected ? ' selected' : ''}>${escapeHtml(l)}</option>`).join('');
}

function zoneNumField(field, label, val, max, cls = 'num-sm', ph = '') {
  return `<label class="details-field"><span>${label}</span><input type="number" class="ch-input mono ${cls}" data-field="${field}" min="0" max="${max}" value="${val}" placeholder="${ph}"></label>`;
}

function zonePairStr(set, a, b) {
  if (!set) return '';
  return a === b ? String(a) : `${a}/${b}`;
}

function renderZoneDetails(ch) {
  const common = `
    <label class="details-field"><span>BW</span><select class="ch-select" data-field="wide">
      <option value="0"${ch.wide ? '' : ' selected'}>12.5k</option><option value="1"${ch.wide ? ' selected' : ''}>25k</option></select></label>
    <label class="details-field"><span>Pwr</span><select class="ch-select" data-field="power">${zoneOpts(ZONE_POWERS, ch.power)}</select></label>
    <label class="inline-check"><input type="checkbox" data-field="rxOnly"${ch.rxOnly ? ' checked' : ''}><span>RX Only</span></label>`;
  let mode = '';
  switch (ch.mode) {
    case OPMODE.FM:
      mode = `
        <label class="details-field"><span>RX</span><select class="ch-select tone-select" data-field="rxTone">${TONE_OPTIONS_HTML}</select></label>
        <label class="details-field"><span>TX</span><select class="ch-select tone-select" data-field="txTone">${TONE_OPTIONS_HTML}</select></label>`;
      break;
    case OPMODE.DMR:
      mode = `
        <label class="details-field" title="Color code 0-15, or RX/TX like 1/2 (blank = Settings)"><span>CC</span>
          <input type="text" class="ch-input mono num-sm" data-field="dmrCc" value="${zonePairStr(ch.dmrCcSet, ch.dmrRxCc, ch.dmrTxCc)}" placeholder="Auto"></label>
        <label class="details-field"><span>TS</span><select class="ch-select" data-field="dmrTs">
          <option value="0"${!ch.dmrTs ? ' selected' : ''}>Auto</option><option value="1"${ch.dmrTs === 1 ? ' selected' : ''}>TS1</option><option value="2"${ch.dmrTs === 2 ? ' selected' : ''}>TS2</option></select></label>
        ${zoneNumField('dmrTg', 'TG', ch.dmrTg || '', 16777215, 'num-md', 'Auto')}
        <label class="inline-check"><input type="checkbox" data-field="dmrPrivate"${ch.dmrPrivate ? ' checked' : ''}><span>Priv</span></label>`;
      break;
    case OPMODE.NXDN:
      mode = zoneNumField('nxdnRan', 'RAN', ch.nxdnRan ?? '', 63, 'num-sm', 'Any')
        + zoneNumField('nxdnTg', 'TG', ch.nxdnTg || '', 65535, 'num-md', 'Auto')
        + zoneNumField('nxdnLcn', 'LCN', ch.nxdnLcn || '', 65535, 'num-sm', '0');
      break;
    case OPMODE.P25:
      mode = `<label class="details-field"><span>NAC 0x</span><input type="text" class="ch-input mono nac-input" data-field="p25Nac" maxlength="3" value="${ch.p25Nac !== null ? ch.p25Nac.toString(16).toUpperCase().padStart(3, '0') : ''}" placeholder="Any"></label>`
        + zoneNumField('p25TxTg', 'TX TG', ch.p25TxTg || '', 65535, 'num-md', 'Auto');
      break;
    case OPMODE.YSF:
      mode = zoneNumField('ysfRxDg', 'RX DG', ch.ysfRxDg || '', 99, 'num-sm', 'Any') + zoneNumField('ysfTxDg', 'TX DG', ch.ysfTxDg ?? '', 99, 'num-sm', 'Auto');
      break;
    case OPMODE.M17:
      mode = `<label class="details-field" title="Channel access number 0-15, or RX/TX like 0/3"><span>CAN</span>
        <input type="text" class="ch-input mono num-sm" data-field="m17Can" value="${zonePairStr(true, ch.m17RxCan, ch.m17TxCan)}"></label>`;
      break;
    default:
      break;
  }
  return `<div class="details-inline">${common}${mode}</div>`;
}

function renderZoneEditor() {
  const { region } = znState;
  const z = znState.zone;
  els.znZoneSelect.innerHTML = region.zones.map((_, i) =>
    `<option value="${i}"${i === z ? ' selected' : ''}>${i + 1}. ${escapeHtml(zoneLabel(region, i))} (${zoneUsed(i)})${i === region.current ? ' *' : ''}</option>`).join('');
  if (document.activeElement !== els.znZoneName) els.znZoneName.value = region.zones[z].name;
  els.znZoneName.placeholder = `Zone ${z + 1}`;
  els.znBadge.textContent = `${zoneUsed(z)} / 100 used · ${region.zones.reduce((n, _, i) => n + zoneUsed(i), 0)} total`;

  const moveOpts = region.zones.map((_, i) => (i === z ? '' : `<option value="${i}">${i + 1}. ${escapeHtml(zoneLabel(region, i))}</option>`)).join('');
  els.znTableBody.innerHTML = region.zones[z].slots.map((ch, s) => {
    if (!ch) {
      return `<tr data-slot="${s}"><td class="col-idx">${s + 1}</td><td colspan="5" class="mono-muted">empty</td>
        <td class="col-actions"><div class="row-actions"><button type="button" class="btn-row-act" data-action="add" title="Add channel" aria-label="Add channel in slot ${s + 1}">+</button></div></td></tr>`;
    }
    return `<tr data-slot="${s}">
      <td class="col-idx">${s + 1}</td>
      <td class="col-name"><input type="text" class="ch-input" data-field="name" maxlength="15" value="${escapeHtml(ch.name)}" placeholder="Channel name"></td>
      <td class="col-mode"><select class="ch-select" data-field="mode">${zoneOpts(ZONE_MODES, ch.mode)}</select></td>
      <td class="col-freq"><input type="text" class="ch-input mono" data-field="rxHz" value="${escapeHtml(formatFreqMhz(ch.rxHz))}"></td>
      <td class="col-tx"><input type="text" class="ch-input mono" data-field="txHz" value="${escapeHtml(formatFreqMhz(ch.txHz))}"${ch.rxOnly ? ' disabled' : ''}></td>
      <td class="col-details">${renderZoneDetails(ch)}</td>
      <td class="col-actions"><div class="row-actions">
        <button type="button" class="btn-row-act" data-action="up" title="Move up" aria-label="Move slot ${s + 1} up"${s === 0 ? ' disabled' : ''}>&uarr;</button>
        <button type="button" class="btn-row-act" data-action="down" title="Move down" aria-label="Move slot ${s + 1} down"${s === 99 ? ' disabled' : ''}>&darr;</button>
        <select class="ch-select" data-action="to-zone" title="Move to another zone (first free slot)" aria-label="Move slot ${s + 1} to zone"><option value="">&rarr; Zone</option>${moveOpts}</select>
        <button type="button" class="btn-row-del" data-action="clear" title="Clear slot" aria-label="Clear slot ${s + 1}">&times;</button>
      </div></td></tr>`;
  }).join('');

  for (const tr of els.znTableBody.querySelectorAll('tr[data-slot]')) {
    const ch = region.zones[z].slots[Number(tr.dataset.slot)];
    if (ch && ch.mode === OPMODE.FM) {
      tr.querySelector('[data-field="rxTone"]').value = ch.rxTone;
      tr.querySelector('[data-field="txTone"]').value = ch.txTone;
    }
  }
}

function zoneInt(text, max, label) {
  const t = String(text).trim();
  const n = t === '' ? 0 : Number(t);
  if (!Number.isInteger(n) || n < 0 || n > max) throw new Error(`${label} must be 0-${max}.`);
  return n;
}

const zoneOptInt = (text, max, label) => (String(text).trim() === '' ? null : zoneInt(text, max, label));

function zonePair(text, max, label) {
  const trimmed = String(text).trim();
  const parts = trimmed.split('/');
  if (parts.length > 2) throw new Error(`${label} must be N or RX/TX.`);
  if (parts.length === 2 && (parts[0].trim() === '' || parts[1].trim() === '')) {
    throw new Error(`${label} must be N or RX/TX (both sides required when using '/').`);
  }
  const a = zoneInt(parts[0], max, label);
  return [a, parts.length > 1 ? zoneInt(parts[1], max, label) : a];
}

function handleZoneTableChange(e) {
  const tr = e.target.closest('tr[data-slot]');
  if (!tr) return;
  const slots = znState.region.zones[znState.zone].slots;
  const s = Number(tr.dataset.slot);
  const ch = slots[s];
  const t = e.target;

  if (t.dataset.action === 'to-zone' && t.value !== '') {
    const dest = znState.region.zones[Number(t.value)].slots;
    const free = dest.indexOf(null);
    if (free < 0) {
      els.znError.textContent = `Zone ${Number(t.value) + 1} is full.`;
      els.znError.classList.remove('hidden');
    } else {
      dest[free] = ch;
      slots[s] = null;
    }
    renderZoneEditor();
    return;
  }

  const f = t.dataset.field;
  if (!ch || !f) return;
  const v = t.type === 'checkbox' ? t.checked : t.value;
  try {
    switch (f) {
      case 'name': ch.name = t.value = v.replace(/[^\x20-\x7E]/g, ''); break; // radio font is ASCII
      case 'mode': {
        const nextMode = Number(v);
        if (nextMode !== OPMODE.FM) ch.wide = false;
        ch.mode = nextMode;
        break;
      }
      case 'rxHz':
      case 'txHz': {
        const hz = parseFreqMhz(v);
        if (!Number.isFinite(hz)) throw new Error('Enter a frequency in MHz, e.g. 145.1750.');
        if (f === 'rxHz' && ch.txHz === ch.rxHz) ch.txHz = hz; // simplex follows RX
        ch[f] = hz;
        break;
      }
      case 'wide': ch.wide = v === '1'; break;
      case 'power': ch.power = Number(v); break;
      case 'rxOnly': ch.rxOnly = v; break;
      case 'rxTone':
      case 'txTone': ch[f] = v; break;
      case 'dmrCc': {
        const trimmed = String(v).trim();
        if (trimmed === '') {
          ch.dmrCcSet = false;
        } else {
          const [rxCc, txCc] = zonePair(trimmed, 15, 'CC');
          ch.dmrRxCc = rxCc;
          ch.dmrTxCc = txCc;
          ch.dmrCcSet = true;
        }
        break;
      }
      case 'dmrTs': ch.dmrTs = Number(v); break;
      case 'dmrTg': ch.dmrTg = zoneInt(v, 16777215, 'TG'); break;
      case 'dmrPrivate': ch.dmrPrivate = v; break;
      case 'nxdnRan': ch.nxdnRan = zoneOptInt(v, 63, 'RAN'); break;
      case 'nxdnTg': ch.nxdnTg = zoneInt(v, 65535, 'TG'); break;
      case 'nxdnLcn': ch.nxdnLcn = zoneInt(v, 65535, 'LCN'); break;
      case 'p25Nac': {
        const h = String(v).trim();
        const n = h === '' ? null : parseInt(h, 16);
        if (!/^[0-9a-f]{0,3}$/i.test(h)) throw new Error('NAC must be hex 000-FFF (blank = Any).');
        ch.p25Nac = n;
        break;
      }
      case 'p25TxTg': ch.p25TxTg = zoneInt(v, 65535, 'TX TG'); break;
      case 'ysfRxDg': ch.ysfRxDg = zoneInt(v, 99, 'RX DG-ID'); break;
      case 'ysfTxDg': ch.ysfTxDg = zoneOptInt(v, 99, 'TX DG-ID'); break;
      case 'm17Can': [ch.m17RxCan, ch.m17TxCan] = zonePair(v, 15, 'CAN'); break;
      default: return;
    }
    els.znError.classList.add('hidden');
  } catch (err) {
    els.znError.textContent = `Slot ${s + 1}: ${err.message}`;
    els.znError.classList.remove('hidden');
  }
  // Re-render only when the row layout or another cell changes (keeps Tab focus otherwise)
  if (['mode', 'rxOnly', 'rxHz'].includes(f) || !els.znError.classList.contains('hidden')) renderZoneEditor();
}

function handleZoneTableClick(e) {
  const btn = e.target.closest('button[data-action]');
  const tr = btn && btn.closest('tr[data-slot]');
  if (!tr) return;
  const slots = znState.region.zones[znState.zone].slots;
  const s = Number(tr.dataset.slot);
  const a = btn.dataset.action;
  if (a === 'add') slots[s] = makeZoneChannel({ name: `CH ${s + 1}` });
  else if (a === 'clear') slots[s] = null;
  else if (a === 'up' || a === 'down') {
    const d = a === 'up' ? s - 1 : s + 1;
    [slots[s], slots[d]] = [slots[d], slots[s]];
  }
  renderZoneEditor();
}

function regionHasChannels() {
  return znState.region.zones.some((zn, i) => zn.name || zoneUsed(i));
}

function loadZoneRegion(bytes, source) {
  znState.region = parseZoneRegion(bytes);
  znState.zone = znState.region.current;
  renderZoneEditor();
  const total = znState.region.zones.reduce((n, _, i) => n + zoneUsed(i), 0);
  showResult(els.znResult, 'success', `<div class="result-title">Loaded zones from ${escapeHtml(source)}</div><div><strong>${total}</strong> channels in 20 zones.</div>`);
}

function buildZoneBytesOrShowError() {
  try {
    return buildZoneRegion(znState.region);
  } catch (err) {
    showResult(els.znResult, 'error', `<div class="result-title">Cannot build zones</div><div>${escapeHtml(err.message)}</div>`);
    return null;
  }
}

async function handleZoneImport(e) {
  const file = e.target.files?.[0];
  e.target.value = '';
  if (!file) return;
  hideResult(els.znResult);
  try {
    let bytes = new Uint8Array(await file.arrayBuffer());
    let source = file.name;
    if (bytes.length === FLASH_LIMITS.FULL_SIZE) {
      bytes = bytes.subarray(ZONE_ADDR, ZONE_ADDR + ZONE_REGION_SIZE);
      source += ' (0x380000 slice)';
    } else if (bytes.length !== ZONE_REGION_SIZE) {
      throw new Error(`Expected zones.bin (${formatBytes(ZONE_REGION_SIZE)}) or a 4 MB backup, got ${formatBytes(bytes.length)}.`);
    }
    if (regionHasChannels() && !window.confirm(`Importing "${file.name}" replaces all zones in the editor. Continue?`)) return;
    loadZoneRegion(bytes, source);
  } catch (err) {
    showResult(els.znResult, 'error', `<div class="result-title">Import Failed</div><div>${escapeHtml(err.message || String(err))}</div>`);
  }
}

// Burn-mode session for the zone region (same steps as runChannelListRead/Flash).
async function runZoneBurn(logTitle, work) {
  if (!state.serialSupported || state.busy) return;
  if (monitor.connected) await disconnectMonitor();
  hideResult(els.znResult);
  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.znResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('zn');
  progress.show('Preparing RAM burner...');
  appendLog(`--- ${logTitle} ---`);
  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(state.manifest.burner.file, state.manifest.burner.md5, 'RAM burner');
    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false }),
    });
    progress.startTimer();
    await work(burner, progress);
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    progress.fail(`${logTitle} failed`);
    showResult(els.znResult, 'error', `<div class="result-title">${escapeHtml(logTitle)} Failed</div><div>${escapeHtml(msg)}</div>`);
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

function runZoneRead() {
  if (regionHasChannels() && !window.confirm('Reading from your radio replaces all zones in the editor. Continue?')) return;
  return runZoneBurn('Read Zones (0x380000, 192 KB)', async (burner, progress) => {
    const { data, md5 } = await burner.readAndVerify(ZONE_ADDR, ZONE_REGION_SIZE, {
      onProgress: (read, total) => progress.update({ status: 'Reading Zones (0x380000)...', current: read, total }),
      onVerifyStart: () => progress.update({ status: 'Verifying MD5...', current: ZONE_REGION_SIZE, total: ZONE_REGION_SIZE, showEta: false }),
    });
    loadZoneRegion(data, 'radio');
    progress.complete('Zones loaded from radio!');
    appendLog(`Read zones from 0x380000 (MD5: ${md5}).`);
  });
}

function runZoneFlash() {
  const bytes = buildZoneBytesOrShowError();
  if (!bytes) return;
  const total = znState.region.zones.reduce((n, _, i) => n + zoneUsed(i), 0);
  const msg = !regionHasChannels()
    ? 'The editor has no zones. Flashing erases every memory channel and zone name at 0x380000 on the radio. Continue?'
    : `Flash ${total} channel${total === 1 ? '' : 's'} across 20 zones (192 KB) to 0x380000?\n\nNote: Zones at 0x380000 require Ultra 62 v2.4.0 or newer. Make sure your radio is in Burn Mode.`;
  if (!window.confirm(msg)) return;
  return runZoneBurn('Flash Zones (0x380000, 192 KB)', async (burner, progress) => {
    const { md5 } = await burner.writeAndVerify(ZONE_ADDR, bytes, {
      onProgress: (sent, total) => progress.update({ status: 'Writing Zones (0x380000)...', current: sent, total }),
      onVerifyStart: () => progress.update({ status: 'Verifying MD5...', current: bytes.length, total: bytes.length, showEta: false }),
    });
    progress.complete('Zones flashed & verified!');
    appendLog(`Zones flash complete (MD5: ${md5}).`);
    showResult(els.znResult, 'success', `
      <div class="result-title">Zones Flashed &amp; MD5 Verified!</div>
      <div>Wrote 20 zones (${formatBytes(bytes.length)}) to <code>0x380000</code>. Turn the radio <strong>OFF</strong>, unplug the cable, and turn it back <strong>ON</strong>.</div>
      <div class="result-hashes">0x380000  zones.bin (${formatBytes(bytes.length)})  MD5: ${escapeHtml(md5)}</div>`);
  });
}

function initZoneEditor() {
  els.znZoneSelect.addEventListener('change', () => {
    znState.zone = Number(els.znZoneSelect.value);
    els.znError.classList.add('hidden');
    renderZoneEditor();
  });
  els.znZoneName.addEventListener('input', () => {
    const clean = els.znZoneName.value.replace(/[^\x20-\x7E]/g, '');
    if (els.znZoneName.value !== clean) els.znZoneName.value = clean;
    const z = znState.zone;
    znState.region.zones[z].name = clean;
    const opt = els.znZoneSelect.options[z];
    if (opt) {
      opt.textContent = `${z + 1}. ${zoneLabel(znState.region, z)} (${zoneUsed(z)})${z === znState.region.current ? ' *' : ''}`;
    }
  });
  els.btnZnClearZone.addEventListener('click', () => {
    if (!zoneUsed(znState.zone) || window.confirm(`Clear all channels in ${zoneLabel(znState.region, znState.zone)}?`)) {
      znState.region.zones[znState.zone].slots.fill(null);
      renderZoneEditor();
    }
  });
  els.znTableBody.addEventListener('change', handleZoneTableChange);
  els.znTableBody.addEventListener('click', handleZoneTableClick);
  els.znImportInput.addEventListener('change', handleZoneImport);
  els.btnZnReadRadio.addEventListener('click', runZoneRead);
  els.btnZnFlash.addEventListener('click', runZoneFlash);
  els.btnZnDownloadBin.addEventListener('click', () => {
    const bytes = buildZoneBytesOrShowError();
    if (bytes) downloadBytes(bytes, `ultra62-zones-${todayDateStamp()}.bin`);
  });
  renderZoneEditor();
}

// ===========================================================================
// TAB 3: SIMPLE LIVE MONITOR
// ===========================================================================

function decodeAx25Callsign(bytes, offset) {
  let call = '';
  for (let i = 0; i < 6; i++) {
    const ch = bytes[offset + i] >>> 1;
    if (ch >= 0x20 && ch <= 0x7e) call += String.fromCharCode(ch);
  }
  call = call.trim();
  const ssidByte = bytes[offset + 6];
  const ssid = (ssidByte >>> 1) & 0x0f;
  const repeated = Boolean(ssidByte & 0x80);
  const last = Boolean(ssidByte & 0x01);
  const full = ssid > 0 ? `${call}-${ssid}` : call;
  return { full, repeated, last };
}

function decodeAx25Frame(frame) {
  if (!frame || frame.length < 16) {
    return { formatted: `[raw ${frame ? frame.length : 0} B]`, src: '', dst: '', path: '', info: '' };
  }
  const dst = decodeAx25Callsign(frame, 0);
  const src = decodeAx25Callsign(frame, 7);
  const digis = [];
  let pos = 14;
  let last = src.last;

  while (!last && pos + 7 <= frame.length && digis.length < 8) {
    const d = decodeAx25Callsign(frame, pos);
    digis.push(d.repeated ? `${d.full}*` : d.full);
    last = d.last;
    pos += 7;
  }

  // Skip AX.25 control (0x03) and PID (0xF0) bytes if present
  if (pos + 2 <= frame.length) pos += 2;

  let info = '';
  for (let i = pos; i < frame.length; i++) {
    const b = frame[i];
    if (b >= 0x20 && b <= 0x7e) info += String.fromCharCode(b);
    else if (b === 0x0a || b === 0x0d) info += ' ';
  }
  info = info.trim();
  const pathStr = digis.length ? `,${digis.join(',')}` : '';
  return {
    src: src.full,
    dst: dst.full,
    path: digis.join(','),
    info,
    formatted: `${src.full}>${dst.full}${pathStr}:${info}`,
  };
}

function setMonitorError(msg) {
  if (!msg) {
    els.monitorError.classList.add('hidden');
    els.monitorError.textContent = '';
  } else {
    els.monitorError.textContent = msg;
    els.monitorError.classList.remove('hidden');
  }
}

function updateMonitorControlsEnabled() {
  const on = monitor.connected;
  els.btnMonitorRefresh.disabled = !on;
  if (els.btnMonitorPng) els.btnMonitorPng.disabled = !on || !monitor.hasFrame;
  if (els.btnMonitorRec) els.btnMonitorRec.disabled = !on && !monitor.recording;
  for (const btn of els.monitorModeSwitcher.querySelectorAll('.mode-btn')) {
    btn.disabled = !on;
    if (!on) btn.classList.remove('active');
  }
  for (const btn of els.monitorKeypad.querySelectorAll('.kp-btn')) {
    btn.disabled = !on;
    if (!on) btn.classList.remove('latched');
  }
  if (!on) {
    monitor.sideLatched = false;
  }

  if (on) {
    els.btnMonitorConnect.textContent = 'Disconnect';
    els.btnMonitorConnect.classList.remove('btn-primary');
    els.btnMonitorConnect.classList.add('btn-danger-outline');
  } else {
    els.btnMonitorConnect.textContent = 'Connect Radio (Live Monitor)';
    els.btnMonitorConnect.classList.add('btn-primary');
    els.btnMonitorConnect.classList.remove('btn-danger-outline');
  }

  updateActionButtons();
}

const FEED_TAG_MAP = Object.freeze({
  call: { cls: 'feed-tag-call', label: 'CALL' },
  aprs: { cls: 'feed-tag-aprs', label: 'APRS' },
  sds: { cls: 'feed-tag-sds', label: 'SDS' },
  raw: { cls: 'feed-tag-raw', label: 'LOG' },
});

function createFeedItemElement(item) {
  const t = FEED_TAG_MAP[item.kind] || FEED_TAG_MAP.raw;
  const div = document.createElement('div');
  div.className = item.kind === 'raw' ? 'feed-item feed-item-raw' : 'feed-item';

  let textHtml = escapeHtml(item.text);
  // WEB-17: Clickable aprs.fi callsign links in APRS feed entries
  if (item.kind === 'aprs' && item.aprsSrc) {
    const srcEsc = escapeHtml(item.aprsSrc);
    const url = `https://aprs.fi/info/a/${encodeURIComponent(item.aprsSrc)}`;
    if (textHtml.startsWith(srcEsc)) {
      textHtml = `<a class="aprs-link" href="${url}" target="_blank" rel="noopener noreferrer" title="View ${srcEsc} on aprs.fi">${srcEsc}</a>${textHtml.slice(srcEsc.length)}`;
    }
  }

  div.innerHTML = `<span class="feed-time" title="${escapeHtml(item.iso || item.time)}">${escapeHtml(item.time)}</span><span class="feed-tag ${t.cls}">${t.label}</span><span class="feed-text">${textHtml}</span>`;
  return div;
}

function isFeedNearBottom() {
  const el = els.monitorFeed;
  return el.scrollHeight - el.scrollTop - el.clientHeight < 36;
}

function pushFeedEntry(kind, text, extra = null) {
  const now = new Date();
  const entry = {
    time: nowTimeStamp(),
    iso: now.toISOString(),
    kind,
    text,
    ...(extra || {}),
  };
  monitor.feed.push(entry);
  if (monitor.feed.length > MAX_FEED_ENTRIES) {
    monitor.feed.shift();
  }
  const shouldShow = monitor.filter === 'all' || kind !== 'raw';
  if (!shouldShow) return;

  // WEB-16: Incremental DOM append + sticky auto-scroll
  const stick = isFeedNearBottom();
  const emptyEl = els.monitorFeed.querySelector('.feed-empty');
  if (emptyEl) emptyEl.remove();

  els.monitorFeed.appendChild(createFeedItemElement(entry));
  while (els.monitorFeed.children.length > MAX_FEED_ENTRIES) {
    els.monitorFeed.removeChild(els.monitorFeed.firstChild);
  }
  if (stick) {
    els.monitorFeed.scrollTop = els.monitorFeed.scrollHeight;
  }
}

function renderMonitorFeed() {
  els.monitorFeed.setAttribute('aria-live', monitor.filter === 'all' ? 'off' : 'polite');
  const items = monitor.filter === 'all'
    ? monitor.feed
    : monitor.feed.filter((item) => item.kind !== 'raw');

  els.monitorFeed.innerHTML = '';
  if (items.length === 0) {
    const emptyMsg = monitor.connected
      ? (monitor.filter === 'all' ? 'Waiting for radio logs...' : 'Listening for calls and APRS packets...')
      : 'Connect your radio to see live calls, decoded APRS packets, and radio logs.';
    els.monitorFeed.innerHTML = `<div class="feed-empty">${escapeHtml(emptyMsg)}</div>`;
    return;
  }

  const frag = document.createDocumentFragment();
  for (const item of items) {
    frag.appendChild(createFeedItemElement(item));
  }
  els.monitorFeed.appendChild(frag);
  els.monitorFeed.scrollTop = els.monitorFeed.scrollHeight;
}

function renderMonitorCallDetails() {
  const st = monitor.lastStatus;
  const info = monitor.lastInfo;
  if (!st) {
    els.monCallBox.innerHTML = '<div class="call-idle-msg">Waiting for radio telemetry&hellip;</div>';
    els.monMetaRow.textContent = '';
    return;
  }

  const m = st.m || '';
  const kvs = [];
  const badges = [];

  if (st.tx === '1') badges.push({ cls: 'call-badge-emg', text: 'Transmitting' });
  else if (st.call === '1' || st.rx === '1') badges.push({ cls: 'call-badge-rx', text: 'Active RX' });
  if (st.enc === '1') badges.push({ cls: 'call-badge-enc', text: st.alg ? `Encrypted (${st.alg})` : 'Encrypted' });
  if (st.emg === '1' || st.alarm === '1') badges.push({ cls: 'call-badge-emg', text: 'Emergency' });
  if (st.g === '1') badges.push({ cls: 'call-badge-info', text: 'Group Call' });
  else if (st.g === '0' && (st.src || st.dst)) badges.push({ cls: 'call-badge-info', text: 'Private Call' });

  const fmtParty = (id, name) => {
    if (name && id) return `${name} (${id})`;
    return name || id || '';
  };

  if (m === 'S') {
    // D-STAR
    if (st.src || st.dst) kvs.push({ label: 'D-STAR MY \u2192 UR', val: `${st.src || '?'} \u2192 ${st.dst || '?'}` });
    if (st.rpt1 || st.rpt2) kvs.push({ label: 'Repeaters', val: [st.rpt1, st.rpt2].filter(Boolean).join(' / ') });
    if (st.txt) kvs.push({ label: 'Slow Data Text', val: st.txt, wide: true });
  } else if (m === 'P') {
    // P25
    const dst = fmtParty(st.dst, st.dstn);
    const src = fmtParty(st.src, st.srcn);
    if (dst) kvs.push({ label: st.g === '0' ? 'Target RID' : 'Talkgroup', val: dst });
    if (src) kvs.push({ label: 'Caller', val: src });
    const net = [
      st.nac ? `NAC 0x${st.nac}` : '',
      st.sys ? `SYS 0x${st.sys}` : '',
      st.site ? `Site ${st.site}` : '',
      st.cch === '1' ? 'Control Ch' : '',
    ].filter(Boolean).join(' \u00b7 ');
    if (net) kvs.push({ label: 'P25 Network', val: net, wide: true });
  } else if (m === 'D') {
    // DMR
    const dst = fmtParty(st.dst, st.dstn);
    const src = fmtParty(st.src, st.srcn);
    if (dst) kvs.push({ label: 'Talkgroup / Dst', val: dst });
    if (src) kvs.push({ label: 'Caller', val: src });
    const dmrNet = [
      st.cc !== undefined ? `CC ${st.cc}` : '',
      st.slot ? `Slot ${st.slot}` : '',
      st.lock === '1' ? 'Locked' : '',
    ].filter(Boolean).join(' \u00b7 ');
    if (dmrNet) kvs.push({ label: 'DMR Sync', val: dmrNet, wide: true });
  } else if (m === 'Y') {
    // YSF
    if (st.src || st.dst) kvs.push({ label: 'Caller \u2192 Dest', val: `${st.src || '?'} \u2192 ${st.dst || '?'}` });
    if (st.dgid !== undefined) kvs.push({ label: 'DG-ID', val: st.dgid });
    if (st.up || st.dn) kvs.push({ label: 'Uplink / Downlink', val: [st.up, st.dn].filter(Boolean).join(' / '), wide: true });
  } else if (m === 'N') {
    // NXDN
    const dst = fmtParty(st.dst, st.dstn);
    const src = fmtParty(st.src, st.srcn);
    if (dst) kvs.push({ label: 'Talkgroup / Dst', val: dst });
    if (src) kvs.push({ label: 'Caller', val: src });
    const nxdnNet = [
      st.ran !== undefined ? `RAN ${st.ran}` : '',
      st.cch === '1' ? 'Control Ch' : '',
      st.lock === '1' ? 'Locked' : '',
    ].filter(Boolean).join(' \u00b7 ');
    if (nxdnNet) kvs.push({ label: 'NXDN Sync', val: nxdnNet, wide: true });
  } else if (m === 'T') {
    // TETRA
    const dst = fmtParty(st.dst, st.dstn);
    const src = fmtParty(st.src, st.srcn);
    if (dst) kvs.push({ label: 'Talkgroup', val: dst });
    if (src) kvs.push({ label: 'Talker', val: src });
    const cellParts = [
      st.mcc && st.mnc ? `MCC ${st.mcc} MNC ${st.mnc}` : '',
      st.la ? `LA ${st.la}${st.lan ? ` (${st.lan})` : ''}` : '',
      st.sync === '1' ? 'Synced' : '',
    ].filter(Boolean).join(' \u00b7 ');
    if (cellParts) kvs.push({ label: 'TETRA Cell', val: cellParts, wide: true });
  } else if (m === 'M') {
    // M17
    if (st.src || st.dst) kvs.push({ label: 'M17 Call', val: `${st.src || '?'} \u2192 ${st.dst || st.m17d || '?'}` });
    if (st.mt) kvs.push({ label: 'Meta Text', val: st.mt, wide: true });
  } else if (m === 'F') {
    // FM
    const fmBw = st.bw === '125' ? '12.5 kHz' : st.bw === '250' ? '25 kHz' : '';
    const tones = [
      st.rte === '1' && st.rt ? `RX ${st.rt}` : '',
      st.tte === '1' && st.tt ? `TX ${st.tt}` : '',
    ].filter(Boolean).join(' \u00b7 ');
    if (fmBw) kvs.push({ label: 'Bandwidth', val: fmBw });
    if (tones) kvs.push({ label: 'Tones', val: tones });
    if (st.txf && st.txf !== st.f) kvs.push({ label: 'TX Freq', val: `${formatFreqMhz(Number(st.txf))} MHz` });
  }

  if (monitor.lastAprs) {
    kvs.push({ label: 'Last APRS Packet', val: monitor.lastAprs.formatted, wide: true });
  }

  if (kvs.length === 0 && badges.length === 0) {
    els.monCallBox.innerHTML = '<div class="call-idle-msg">Standing by &mdash; no active call.</div>';
  } else {
    const gridHtml = kvs.length
      ? `<div class="call-kv-grid">${kvs
          .map(
            (kv) =>
              `<div class="call-kv${kv.wide ? ' call-kv-wide' : ''}"><span class="call-kv-label">${escapeHtml(kv.label)}</span><span class="call-kv-val">${escapeHtml(kv.val)}</span></div>`
          )
          .join('')}</div>`
      : '';
    const badgesHtml = badges.length
      ? `<div class="call-flags-row">${badges
          .map((b) => `<span class="call-badge ${b.cls}">${escapeHtml(b.text)}</span>`)
          .join('')}</div>`
      : '';
    els.monCallBox.innerHTML = gridHtml + badgesHtml;
  }

  // Secondary telemetry row from PCLINK_INFO
  const meta = [];
  if (info) {
    if (info.se !== undefined) meta.push(`SE: ${info.se}%`);
    if (info.good !== undefined || info.bad !== undefined) {
      meta.push(`Frames: ${info.good ?? 0} ok / ${info.bad ?? 0} bad`);
    }
    if (info.aprs === '1') {
      meta.push(`APRS ON (RX ${info.arx ?? 0} / TX ${info.atx ?? 0})`);
    } else if (Number(info.arx) > 0 || Number(info.atx) > 0) {
      meta.push(`APRS RX ${info.arx ?? 0} / TX ${info.atx ?? 0}`);
    }
  }
  els.monMetaRow.textContent = meta.join('  \u00b7  ');
}

function markMonitorPacketSeen() {
    monitor.hasPacket = true;
}

function clearMonitorWatchdog() {
  if (monitor.watchdogTimer) {
    clearTimeout(monitor.watchdogTimer);
    monitor.watchdogTimer = null;
  }
  if (monitor.watchdogMessage && els.monitorError.textContent === monitor.watchdogMessage) {
    setMonitorError('');
  }
  monitor.watchdogMessage = '';
}

function monitorLinkDiagnostics() {
  const d = monitor.client.diagnostics;
  return `115200 baud; bytes: ${d.bytesIn}; packets: ${d.packetsOk}; `
    + `CRC errors: ${d.crcErrors}; header errors: ${d.headerErrors}; `
    + `read errors: ${d.readErrors}; log lines: ${d.logLineCount}`;
}

function requestMonitorSnapshot(screen, settings) {
  if (!monitor.connected || monitor.snapshotPending) return;
  const requests = [];
  if (screen) requests.push(monitor.client.requestScreen());
  if (settings) requests.push(monitor.client.requestSettings());
  if (!requests.length) return;
  const pending = Promise.allSettled(requests);
  monitor.snapshotPending = pending;
  pending.then((results) => {
    // A previous connection may finish its write after disconnect.
    if (monitor.snapshotPending !== pending) return;
    const failed = results.find((result) => result.status === 'rejected');
    monitor.snapshotError = failed ? formatSerialError(failed.reason) : '';
    monitor.snapshotPending = null;
  });
}

function monitorWatchdogTick() {
  monitor.watchdogTimer = null;
  if (!monitor.connected) return;
  const d = monitor.client.diagnostics;
  const now = Date.now();
  const elapsed = now - (d.lastPacketAt || d.connectedAt);
  const silent = elapsed >= 5000;
  const screenMissing = !monitor.hasFrame;
  const settingsMissing = !monitor.lastSettings;
  const incomplete = screenMissing || settingsMissing;
  const diagnostics = monitorLinkDiagnostics();
  els.btnMonitorConnect.title = diagnostics;
  if (screenMissing) {
    els.monitorCanvasOverlay.textContent = `Waiting for the radio's screen. ${diagnostics}`;
  }

  let message = '';
  if (silent) {
    if (!d.bytesIn || (d.lastReadAt && now - d.lastReadAt >= 5000)) {
      message = d.bytesIn
        ? 'Data from the cable stopped.'
        : 'The port is open, but not a single byte came from the cable.';
    } else if (d.logLineCount && !d.packetsOk && !d.crcErrors && !d.headerErrors) {
      message = 'Log lines are coming in, but the radio sends no monitor packets yet.';
    } else {
      message = 'Data is coming in, but no valid monitor packet for over 5 seconds.';
    }
    message += ' Make sure your C62 is powered ON normally (NOT in Burn Mode), the 2-pin cable is pushed all the way in, and the correct COM port was selected.';
  } else if (incomplete && now - d.connectedAt >= 5000) {
    const missing = [screenMissing ? 'the screen' : '', settingsMissing ? 'the settings' : '']
      .filter(Boolean).join(' and ');
    message = `Telemetry is coming in, but still missing: ${missing}.`;
  }

  // Retry only read-only screen/settings requests, at a bounded cadence.
  // Do not interfere with an acknowledged settings write in progress.
  if (message) {
    message += ` ${diagnostics}.`;
    if (d.lastReadError) message += ` Last read error: ${d.lastReadError}.`;
    if (monitor.snapshotError) message += ` Request to the radio: ${monitor.snapshotError}.`;
    if (!monitor.snapshotPending && !monitor.settingInFlight
        && monitor.watchdogRetries < 3 && now - monitor.watchdogLastRetry >= 3000) {
      monitor.watchdogRetries++;
      monitor.watchdogLastRetry = now;
      requestMonitorSnapshot(silent || screenMissing, silent || settingsMissing);
    }
  } else if (!incomplete && !silent) {
    // A later outage gets its own limited set of retries.
    monitor.watchdogRetries = 0;
  }

  if (!els.monitorError.textContent || els.monitorError.textContent === monitor.watchdogMessage) {
    if (message || monitor.watchdogMessage) setMonitorError(message);
  }
  monitor.watchdogMessage = message;
  monitor.watchdogTimer = setTimeout(monitorWatchdogTick, 1000);
}

function startMonitorWatchdog() {
  clearMonitorWatchdog();
  monitor.watchdogRetries = 0;
  monitor.watchdogLastRetry = Date.now();
  monitor.watchdogTimer = setTimeout(monitorWatchdogTick, 1000);
}

function updateMonitorVersionNotice(radioVer) {
  if (!els.monitorVerPill || !els.monitorUpdateBanner) return;
  if (!radioVer) {
    els.monitorVerPill.classList.add('hidden');
    els.monitorUpdateBanner.classList.add('hidden');
    return;
  }
  els.monitorVerPill.textContent = `FW ${radioVer}`;
  els.monitorVerPill.classList.remove('hidden');

  const radioSem = extractSemver(radioVer);
  const manSem = extractSemver(state.manifest.version);
  if (radioSem && manSem && compareSemver(manSem, radioSem) > 0) {
    els.monitorUpdateBanner.innerHTML = `<strong>Firmware update available:</strong> Radio is running <code>${escapeHtml(radioVer)}</code>; <strong>${escapeHtml(state.manifest.version)}</strong> is ready on the <a href="#flash" id="link-goto-flash-update">Flash Radio tab</a>.`;
    els.monitorUpdateBanner.classList.remove('hidden');
    const link = $('link-goto-flash-update');
    if (link) {
      link.addEventListener('click', (e) => {
        e.preventDefault();
        switchTab('flash', true);
      });
    }
  } else {
    els.monitorUpdateBanner.classList.add('hidden');
  }
}

// --- WEB-06: Live Radio Settings Schema & Panel (no @p PTT or @x APRS TX) ---
const TIMER_OPTIONS = [
  ['0', 'Off'], ['1', '5 s'], ['2', '10 s'], ['3', '15 s'], ['4', '20 s'],
  ['5', '25 s'], ['6', '30 s'], ['7', '1 min'], ['8', '2 min'], ['9', '3 min'],
  ['10', '4 min'], ['11', '5 min'], ['12', '15 min'], ['13', '30 min'],
  ['14', '45 min'], ['15', '1 hr'],
];

const SQL_LEVEL_OPTIONS = Array.from({ length: 10 }, (_, level) => [
  String(level), level === 0 ? '0 (open)' : `SQL ${level}`,
]);

// 11 needs the data of the radio's factory firmware in its flash; without it
// the radio uses level 10
const DNS_LEVEL_OPTIONS = Array.from({ length: 12 }, (_, level) => [
  String(level), level === 0 ? 'Off' : level === 11 ? 'Factory' : `Level ${level}`,
]);

const DNS_RUN_OPTIONS = [
  ['0', 'Off'], ['1', 'On, waiting for a signal'], ['2', 'Cleaning the audio'],
  ['3', 'Stopped: took too long, plain audio'],
];

const POWER_CAL_POINT_ITEMS = [
  ...Array.from({ length: 5 }, (_, point) => ({
    key: `pv${point}`,
    label: `VHF, point ${point + 1}`,
    type: 'calibrationPoint',
  })),
  ...Array.from({ length: 5 }, (_, point) => ({
    key: `pu${point}`,
    label: `UHF, point ${point + 1}`,
    type: 'calibrationPoint',
  })),
];

const SQUELCH_CAL_POINT_ITEMS = [
  ...['v', 'u'].flatMap((band) => Array.from({ length: 5 }, (_, point) =>
    Array.from({ length: 9 }, (_, index) => ({
      key: `k${band}${point}${index + 1}`,
      label: `${band === 'v' ? 'VHF' : 'UHF'}, point ${point + 1}, SQL ${index + 1}`,
      type: 'squelchCalibrationPoint',
    }))
  )).flat(),
];

const SETTINGS_GROUPS = [
  {
    title: 'Display',
    items: [
      { key: 'bri', label: 'Brightness (%)', type: 'number', min: 5, max: 100 },
      { key: 'tmr', label: 'Backlight Timer', type: 'select', options: TIMER_OPTIONS },
      { key: 'dimt', label: 'Dim Timer', type: 'select', options: TIMER_OPTIONS },
      { key: 'diml', label: 'Dim Level (0=Default, 5-90%)', type: 'number', min: 0, max: 90 },
      { key: 'bat', label: 'Battery Display', type: 'select', options: [['0', 'Icon + %'], ['1', 'Icon'], ['2', 'Percent'], ['3', '% in Icon']] },
    ],
  },
  {
    title: 'Radio & FM',
    items: [
      { key: 'sqlv', label: 'Squelch VHF (100-180 MHz)', type: 'select', options: SQL_LEVEL_OPTIONS },
      { key: 'sqlu', label: 'Squelch UHF (200-600 MHz)', type: 'select', options: SQL_LEVEL_OPTIONS },
      { key: 'aidns', label: 'DNS RX (FM noise reduction)', type: 'select',
        options: DNS_LEVEL_OPTIONS },
      { key: 'amdns', label: 'AM DNS RX (airband noise reduction)', type: 'select',
        options: DNS_LEVEL_OPTIONS },
      { key: 'aidnsrun', label: 'DNS RX Status (FM)', type: 'status', options: DNS_RUN_OPTIONS },
      { key: 'amdnsrun', label: 'AM DNS RX Status', type: 'status', options: DNS_RUN_OPTIONS },
      { key: 'tot', label: 'TX Timeout (TOT)', type: 'select', options: [['0', '180 s'], ['1', '60 s'], ['2', '120 s'], ['3', 'Off']] },
      { key: 'bcl', label: 'FM Busy Channel Lockout', type: 'select', options: [['0', 'Off'], ['1', 'Carrier'], ['2', 'Diff Tone']] },
      { key: 'kbeep', label: 'Key Beep', type: 'check' },
      { key: 'ssnd', label: 'Mute Startup Sound', type: 'check' },
      { key: 'tp', label: 'Talk Permit Tone (style)', type: 'number', min: 0, max: 6 },
      { key: 'rog', label: 'Roger Beep (style)', type: 'number', min: 0, max: 8 },
      { key: 'vox', label: 'VOX Level (0=Off)', type: 'number', min: 0, max: 10 },
      { key: 'voxd', label: 'VOX Delay (index)', type: 'number', min: 0, max: 4 },
      { key: 'scanr', label: 'Scan Resume', type: 'select', options: [['0', 'Carrier'], ['3', 'Time 2 s'], ['1', 'Time 5 s'], ['4', 'Time 10 s'], ['5', 'Time 15 s'], ['6', 'Time 30 s'], ['2', 'Stop']] },
      { key: 'scansp', label: 'Scan Speed', type: 'select', options: [['0', 'Fast'], ['1', 'Normal'], ['2', 'Slow']] },
      { key: 'scanall', label: 'Scan All Modes', type: 'check' },
      { key: 'hash', label: '# Key in TX', type: 'select', options: [['0', 'DTMF #'], ['1', '1750 Hz Tone']] },
      { key: 'fmsave', label: 'Save FM Calls', type: 'check' },
    ],
  },
  {
    title: 'APRS',
    items: [
      { key: 'call', label: 'Callsign (shared M17/APRS)', type: 'text', maxLen: 9 },
      { key: 'assid', label: 'APRS SSID (0=Default 7, 1-16)', type: 'number', min: 0, max: 16 },
      { key: 'amsg', label: 'Beacon Message Preset', type: 'select', options: [['0', 'Preset 0'], ['1', 'Preset 1'], ['2', 'Preset 2'], ['3', 'Preset 3'], ['4', 'Preset 4'], ['5', 'Preset 5']] },
      { key: 'aint', label: 'Auto Beacon Interval', type: 'select', options: [['0', 'Off'], ['1', '10 min'], ['2', '20 min'], ['3', '30 min'], ['4', '60 min']] },
      { key: 'asym', label: 'APRS Symbol Preset', type: 'select', options: [['0', 'Walker'], ['1', 'Car'], ['2', 'House'], ['3', 'Truck'], ['4', 'Bike'], ['5', 'Moto'], ['6', 'Camp'], ['7', 'Digi']] },
      { key: 'apath', label: 'APRS Path Preset', type: 'select', options: [['0', 'WIDE1-1'], ['1', 'WIDE1-1,WIDE2-1'], ['2', 'WIDE2-1'], ['3', 'ARISS'], ['4', 'Direct (none)']] },
      { key: 'alat', label: 'Latitude (deg, e.g. -34.9285)', type: 'coord', min: -90, max: 90 },
      { key: 'alon', label: 'Longitude (deg, e.g. 138.6007)', type: 'coord', min: -180, max: 180 },
      { key: 'acmt', label: 'Custom APRS Comment', type: 'text', maxLen: 15 },
    ],
  },
  {
    title: 'M17',
    items: [
      { key: 'can', label: 'M17 CAN (0-15)', type: 'number', min: 0, max: 15 },
      { key: 'canrx', label: 'Check M17 CAN on RX', type: 'check' },
      { key: 'meta', label: 'M17 Meta Text', type: 'text', maxLen: 52 },
      { key: 'm17save', label: 'Save M17 Calls', type: 'check' },
    ],
  },
  {
    title: 'DMR',
    items: [
      { key: 'slot', label: 'RX Timeslot Filter', type: 'select', options: [['0', 'Both'], ['1', 'TS1'], ['2', 'TS2']] },
      { key: 'cc', label: 'RX Colour Code (0=Any, 1-16=CC0-15)', type: 'number', min: 0, max: 16 },
      { key: 'dtxcc', label: 'TX Colour Code (0=Follow RX CC, 1-16=CC0-15)', type: 'number', min: 0, max: 16 },
      { key: 'dtxtg', label: 'TX Talkgroup (0=Default)', type: 'number', min: 0, max: 16777215 },
      { key: 'dtxid', label: 'TX Radio ID (0=Default)', type: 'number', min: 0, max: 16777215 },
      { key: 'dsave', label: 'Save DMR Calls', type: 'check' },
    ],
  },
  {
    title: 'NXDN',
    items: [
      { key: 'nran', label: 'RX RAN (0=Any, 1-64=RAN0-63)', type: 'number', min: 0, max: 64 },
      { key: 'nfol', label: 'Follow Trunked Grants', type: 'check' },
      { key: 'nhide', label: 'Hide Encrypted Calls', type: 'check' },
      { key: 'ntxtg', label: 'TX Talkgroup (0=1)', type: 'number', min: 0, max: 65535 },
      { key: 'ntxid', label: 'TX Unit ID (0=1)', type: 'number', min: 0, max: 65535 },
      { key: 'nsave', label: 'Save NXDN Calls', type: 'check' },
    ],
  },
  {
    title: 'P25 & YSF',
    items: [
      { key: 'pnac', label: 'P25 RX NAC (0=Any, 1-4096=NAC+1)', type: 'number', min: 0, max: 4096 },
      { key: 'pfol', label: 'P25 Follow Trunk Grants', type: 'check' },
      { key: 'penc', label: 'P25 Show Encrypted', type: 'check' },
      { key: 'ydgid', label: 'YSF RX DG-ID (0=Any, 1-99)', type: 'number', min: 0, max: 99 },
    ],
  },
  {
    title: 'TETRA',
    items: [
      { key: 'tfol', label: 'Follow Calls', type: 'check' },
      { key: 'tjoin', label: 'Late Entry Join', type: 'check' },
      { key: 'troam', label: 'Cell Roaming', type: 'check' },
      { key: 'talarm', label: 'Alarm Beep', type: 'check' },
      { key: 'tkeep', label: 'Keep TG Filter', type: 'check' },
      { key: 'tlast', label: 'Show Last Call', type: 'check' },
      { key: 'tafc', label: 'TETRA AFC', type: 'check' },
      { key: 'tsave', label: 'Save TETRA Calls', type: 'select', options: [['0', 'Off'], ['1', 'All'], ['2', 'Marked'], ['3', 'In Filter']] },
    ],
  },
  {
    title: 'Accessibility',
    items: [
      { key: 'latch', label: 'Auto-Latch Side Shortcuts', type: 'check' },
      { key: 'vp', label: 'Voice Prompts', type: 'select', options: [['0', 'Off'], ['1', 'Beep'], ['2', 'Low'], ['3', 'Medium'], ['4', 'High']] },
      { key: 'phon', label: 'Phonetic Spelling', type: 'check' },
    ],
  },
  {
    folded: true,
    title: 'Transmit Power Calibration',
    description: 'PWM of the power control for 5 to 10 W at the ten frequencies calibrated in the factory. 5 W is the factory\'s own and fixed; 6 to 10 W start on a line up to the factory\'s maximum and can be set in steps of 0.1 %. PWM is not a power measurement: use a 50 ohm dummy load and a wattmeter.',
    items: [
      ...POWER_CAL_POINT_ITEMS,
      {
        key: 'pcalst',
        label: 'Calibration status',
        type: 'status',
        options: [
          ['0', 'Computed 5-10 W in use, nothing changed'],
          ['1', 'All 10 points saved'],
          ['2', 'Saved data damaged or of another radio: 5 W only'],
          ['3', 'Factory calibration missing or damaged: 5 W only'],
          ['4', 'Some points saved, the others computed'],
    ],
  },
  {
        key: 'pcalmask',
        label: 'Changed points (bit mask)',
        type: 'readonly',
      },
    ],
  },
  {
    folded: true,
    title: 'Squelch Calibration (90 rows)',
    description: 'BK4819 readings (RSSI, noise, glitch) at which the squelch opens and closes, for levels 1 to 9 at five factory frequencies of each band; in between they are interpolated. It opens when all three agree and closes when any one fails; airband AM goes by the RSSI alone. RSSI is in half dB from -160 dBm. Live values fill in when the radio is tuned to that frequency.',
    items: [
      ...SQUELCH_CAL_POINT_ITEMS,
      {
        key: 'scalst',
        label: 'Table status',
        type: 'status',
        options: [
          ['0', 'Default table in use'],
          ['1', 'All 90 rows saved'],
          ['2', 'A saved block is damaged: defaults used for it'],
          ['3', 'Factory frequency points missing: defaults used'],
          ['4', 'Some rows saved, the others default'],
        ],
      },
      { key: 'scalmask', label: 'Changed points (bit mask)', type: 'readonly' },
      { key: 'scalrows', label: 'Changed rows (0-90)', type: 'readonly' },
    ],
  },
];

function clearSettingAckTimer() {
  if (monitor.settingAckTimer) clearTimeout(monitor.settingAckTimer);
  monitor.settingAckTimer = null;
}

function nextSettingToken() {
  let token = monitor.settingTokenNext >>> 0;
  if (token === 0) token = 1;
  monitor.settingTokenNext = (token + 1) >>> 0;
  if (monitor.settingTokenNext === 0) monitor.settingTokenNext = 1;
  return token;
}

function requestSettingBaseline() {
  if (!monitor.connected || !monitor.client || !monitor.settingsResyncPending
      || monitor.settingsResyncRequestInFlight) return;
  monitor.settingsResyncRequestInFlight = true;
  clearSettingAckTimer();
  monitor.client.requestSettings()
    .catch((err) => {
      if (monitor.settingsResyncPending) setMonitorError(formatSerialError(err));
    })
    .finally(() => {
      monitor.settingsResyncRequestInFlight = false;
      if (monitor.settingsResyncPending) {
        monitor.settingAckTimer = setTimeout(requestSettingBaseline, 1500);
      }
    });
}

function pumpSettingQueue() {
  if (!monitor.connected || !monitor.client || monitor.settingInFlight
      || monitor.settingsResyncPending
      || !Number.isInteger(monitor.settingsRevision)
      || monitor.settingsQueue.length === 0) return;

  const item = monitor.settingsQueue.shift();
  item.baseRevision = monitor.settingsRevision >>> 0;
  item.token = nextSettingToken();
  monitor.settingInFlight = item;
  monitor.client.setSetting(item.key, item.value, item.token)
    .then(() => monitor.client?.requestSettings())
    .catch((err) => {
      if (monitor.settingInFlight !== item) return;
      monitor.settingInFlight = null;
      monitor.settingsRevision = null;
      monitor.settingsResyncPending = true;
      clearSettingAckTimer();
      setMonitorError(formatSerialError(err));
      requestSettingBaseline();
    });

  clearSettingAckTimer();
  monitor.settingAckTimer = setTimeout(() => {
    if (monitor.settingInFlight !== item) return;
    monitor.client?.requestSettings().catch(() => {});
    monitor.settingAckTimer = setTimeout(() => {
      if (monitor.settingInFlight !== item) return;
      monitor.settingInFlight = null;
      monitor.settingsRevision = null;
      monitor.settingsResyncPending = true;
      setMonitorError(`The radio did not confirm "${item.key}". Do not count on it being saved.`);
      requestSettingBaseline();
    }, 2500);
  }, 1200);
}

function queueSetting(key, value) {
  const text = String(value);
  for (let i = monitor.settingsQueue.length - 1; i >= 0; i--) {
    if (monitor.settingsQueue[i].key === key) {
      monitor.settingsQueue[i].value = text;
      pumpSettingQueue();
      return;
    }
  }
  monitor.settingsQueue.push({ key, value: text, baseRevision: null, token: null });
  pumpSettingQueue();
}

function sendSettingDebounced(key, value, immediate = false) {
  if (!monitor.connected || !monitor.client) return;
  const prev = monitor.settingsTimers.get(key);
  if (prev) clearTimeout(prev);
  const fire = () => {
    monitor.settingsTimers.delete(key);
    if (!monitor.connected || !monitor.client) return;
    if (monitor.lastSettings && monitor.lastSettings.srev === undefined) {
      // Firmware that does not confirm settings
      monitor.client.setSetting(key, value).catch((err) => setMonitorError(formatSerialError(err)));
      return;
    }
    queueSetting(key, value);
  };
  if (immediate) {
    fire();
  } else {
    monitor.settingsTimers.set(key, setTimeout(fire, 350));
  }
}

function parsePowerCalibrationValue(raw) {
  const match = /^([1-9]\d*):(\d{1,4}(?:,\d{1,4}){5})$/.exec(raw);
  if (!match) return null;

  const frequencyHz = Number(match[1]);
  const duty = match[2].split(',').map(Number);
  if (!Number.isSafeInteger(frequencyHz) || frequencyHz > 0xFFFFFFFF) {
    return null;
  }
  if (duty.some((value) => !Number.isInteger(value) || value < 1 || value > 1000)) {
    return null;
  }
  return { frequencyHz, duty };
}

function parseSquelchCalibrationValue(raw) {
  const match = /^(\d+):(\d+),(\d+),(\d+),(\d+),(\d+),(\d+)$/.exec(raw);
  if (!match) return null;
  const frequencyHz = Number(match[1]);
  const rssiOpen = Number(match[2]);
  const rssiClose = Number(match[3]);
  const noiseOpen = Number(match[4]);
  const noiseClose = Number(match[5]);
  const glitchOpen = Number(match[6]);
  const glitchClose = Number(match[7]);
  const values = {
    frequencyHz, rssiOpen, rssiClose, noiseOpen, noiseClose,
    glitchOpen, glitchClose,
  };
  return squelchCalibrationValid(values) ? values : null;
}

function squelchCalibrationValid(value) {
  return Number.isSafeInteger(value.frequencyHz) && value.frequencyHz > 0
    && value.frequencyHz <= 0xFFFFFFFF
    && Number.isInteger(value.rssiOpen) && value.rssiOpen >= 0 && value.rssiOpen <= 255
    && Number.isInteger(value.rssiClose) && value.rssiClose >= 0
    && value.rssiClose <= value.rssiOpen
    && Number.isInteger(value.noiseOpen) && value.noiseOpen >= 0 && value.noiseOpen <= 127
    && Number.isInteger(value.noiseClose) && value.noiseClose >= value.noiseOpen
    && value.noiseClose <= 127
    && Number.isInteger(value.glitchOpen) && value.glitchOpen >= 0
    && value.glitchOpen <= 255
    && Number.isInteger(value.glitchClose) && value.glitchClose >= value.glitchOpen
    && value.glitchClose <= 255;
}

function readSquelchCalibration(control) {
  const read = (name) => Number(control.querySelector(`[data-sql-${name}]`)?.value);
  return {
    frequencyHz: Number(control.dataset.calFrequencyHz),
    rssiOpen: read('rssi-open'),
    rssiClose: read('rssi-close'),
    noiseOpen: read('noise-open'),
    noiseClose: read('noise-close'),
    glitchOpen: read('glitch-open'),
    glitchClose: read('glitch-close'),
  };
}

function formatSquelchCalibration(value) {
  return `${value.frequencyHz}:${value.rssiOpen},${value.rssiClose},${value.noiseOpen},${value.noiseClose},${value.glitchOpen},${value.glitchClose}`;
}

function setSquelchCalibrationValidity(control, valid) {
  const message = valid ? '' : 'RSSI 0-255 (close at or below open); noise 0-127 and glitch 0-255 (close at or above open)';
  for (const field of control.querySelectorAll('[data-sql-edit]')) {
    field.setCustomValidity(message);
  }
}

function formatCalibrationFrequency(frequencyHz) {
  return (frequencyHz / 1000000).toFixed(6).replace(/0+$/, '').replace(/\.$/, '');
}

function calibrationDutyFields(control) {
  return [...control.querySelectorAll('[data-cal-duty]')];
}

function readCalibrationDuty(control) {
  return calibrationDutyFields(control).map((field) => {
    const raw = field.value.trim();
    if (raw === '') return Number.NaN;
    const percent = Number(raw);
    const permille = Math.round(percent * 10);
    return Number.isFinite(percent) && Math.abs(percent * 10 - permille) < 1e-9
      ? permille
      : Number.NaN;
  });
}

function calibrationDutyValid(duty) {
  return duty.length === 6 && duty.every((value, index) => Number.isInteger(value)
    && value >= 1 && value <= 1000 && (index === 0 || value > duty[index - 1]));
}

function setCalibrationValidity(control, valid) {
  const message = valid ? '' : 'Enter six strictly rising PWM values, 0.1 to 100.0 % in steps of 0.1 %';
  for (const field of calibrationDutyFields(control)) field.setCustomValidity(message);
}

function createSettingRow(it) {
  const complex = it.type === 'calibrationPoint' || it.type === 'squelchCalibrationPoint';
  const dnsLevel = ['aidns', 'amdns'].includes(it.key);
  const row = document.createElement(complex || dnsLevel ? 'div' : 'label');
  row.className = it.type === 'check' ? 'setting-row setting-row-check' : 'setting-row';
  if (complex) row.classList.add('setting-row-wide');
  if (it.type === 'check') {
    row.innerHTML = `<input type="checkbox" data-skey="${it.key}" data-stype="check"><span>${escapeHtml(it.label)}</span>`;
  } else if (it.type === 'select') {
    const opts = it.options.map(([v, lbl]) => `<option value="${v}">${escapeHtml(lbl)}</option>`).join('');
    const select = `<select class="ch-select" data-skey="${it.key}" data-stype="select" aria-label="${escapeHtml(it.label)}">${opts}</select>`;
    row.innerHTML = dnsLevel
      ? `<span>${escapeHtml(it.label)}</span><div>${select} <button type="button" class="btn-text" data-aidns-activate="${it.key}">Apply</button></div>`
      : `<span>${escapeHtml(it.label)}</span>${select}`;
  } else if (it.type === 'status') {
    const opts = it.options.map(([v, lbl]) => `<option value="${v}">${escapeHtml(lbl)}</option>`).join('');
    row.innerHTML = `<span>${escapeHtml(it.label)}</span><select class="ch-select" data-skey="${it.key}" data-stype="status" disabled>${opts}</select>`;
  } else if (it.type === 'coord') {
    row.innerHTML = `<span>${escapeHtml(it.label)}</span><input type="number" step="0.0001" min="${it.min}" max="${it.max}" class="ch-input mono" data-skey="${it.key}" data-stype="coord">`;
  } else if (it.type === 'number') {
    row.innerHTML = `<span>${escapeHtml(it.label)}</span><input type="number" min="${it.min}" max="${it.max}" step="${it.step || 1}" class="ch-input mono" data-skey="${it.key}" data-stype="number">`;
  } else if (it.type === 'calibrationPoint') {
    const dutyInputs = [5, 6, 7, 8, 9, 10].map((watts, index) => `
      <label style="display:flex;flex-direction:column;gap:2px;min-width:0">
        <span style="font-size:.68rem;text-align:center">${watts} W</span>
        <input type="number" min="0.1" max="100" step="0.1" inputmode="decimal"
          class="ch-input mono" data-cal-duty="${index}" aria-label="PWM for ${watts} W"
          title="${index === 0 ? 'The factory 5 W point is fixed' : `PWM for ${watts} W: 0.1-100.0 %`}"
          ${index === 0 ? 'readonly aria-readonly="true"' : ''}>
      </label>`).join('');
    row.innerHTML = `
      <span>${escapeHtml(it.label)} — PWM, %</span>
      <div data-skey="${it.key}" data-stype="calibrationPoint"
        style="display:flex;align-items:flex-end;gap:6px;min-width:0">
        <label style="display:flex;flex-direction:column;gap:2px;flex:0 0 6rem">
          <span style="font-size:.68rem;text-align:center">MHz</span>
          <input type="text" class="ch-input mono" data-cal-frequency readonly
            aria-label="Factory calibration frequency">
        </label>
        <span style="display:grid;grid-template-columns:repeat(6,minmax(2.6rem,1fr));gap:3px;min-width:0;flex:1">
          ${dutyInputs}
        </span>
      </div>`;
  } else if (it.type === 'squelchCalibrationPoint') {
    row.innerHTML = `
      <span>${escapeHtml(it.label)}</span>
      <div data-skey="${it.key}" data-stype="squelchCalibrationPoint"
        class="sql-cal-row">
        <label><span>MHz</span><input type="text" class="ch-input mono" data-sql-frequency readonly></label>
        <label><span>RSSI open</span><input type="number" min="0" max="255" step="1" class="ch-input mono" data-sql-edit data-sql-rssi-open></label>
        <label><span>RSSI close</span><input type="number" min="0" max="255" step="1" class="ch-input mono" data-sql-edit data-sql-rssi-close></label>
        <label><span>Noise open</span><input type="number" min="0" max="127" step="1" class="ch-input mono" data-sql-edit data-sql-noise-open></label>
        <label><span>Noise close</span><input type="number" min="0" max="127" step="1" class="ch-input mono" data-sql-edit data-sql-noise-close></label>
        <label><span>Glitch open</span><input type="number" min="0" max="255" step="1" class="ch-input mono" data-sql-edit data-sql-glitch-open></label>
        <label><span>Glitch close</span><input type="number" min="0" max="255" step="1" class="ch-input mono" data-sql-edit data-sql-glitch-close></label>
        <label><span>Live RSSI</span><input type="text" class="ch-input mono sql-live" data-sql-live-rssi value="—" readonly></label>
        <label><span>Live noise</span><input type="text" class="ch-input mono sql-live" data-sql-live-noise value="—" readonly></label>
        <label><span>Live glitch</span><input type="text" class="ch-input mono sql-live" data-sql-live-glitch value="—" readonly></label>
      </div>`;
  } else if (it.type === 'readonly') {
    row.innerHTML = `<span>${escapeHtml(it.label)}</span><input type="text" class="ch-input mono" data-skey="${it.key}" data-stype="readonly" readonly>`;
  } else {
    row.innerHTML = `<span>${escapeHtml(it.label)}</span><input type="text" maxlength="${it.maxLen || 32}" class="ch-input mono" data-skey="${it.key}" data-stype="text">`;
  }
  return row;
}

function renderRadioSettingsPanel(settings, confirmedKeys = new Set()) {
  if (!els.monitorSettingsBody) return;
  if (!settings || Object.keys(settings).length === 0) {
    els.monitorSettingsBody.innerHTML = '<p class="helper-text">Connect your radio in normal power-on mode to view and change live radio settings.</p>';
    if (els.monitorSettingsStatus) els.monitorSettingsStatus.textContent = 'Connect radio to view & edit';
    return;
  }

  let groupsWrap = els.monitorSettingsBody.querySelector('.settings-groups');
  if (!groupsWrap) {
    groupsWrap = document.createElement('div');
    groupsWrap.className = 'settings-groups';
    els.monitorSettingsBody.innerHTML = '';
    els.monitorSettingsBody.appendChild(groupsWrap);
  }

  // Dynamically append any groups/controls that arrived in later multi-packet PCLINK_SETTINGS chunks.
  for (let gi = 0; gi < SETTINGS_GROUPS.length; gi++) {
    const grp = SETTINGS_GROUPS[gi];
    const present = grp.items.filter((it) => Object.prototype.hasOwnProperty.call(settings, it.key));
    if (present.length === 0) continue;

    let sec = groupsWrap.querySelector(`.settings-group[data-sgroup="${gi}"]`);
    let grid;
    if (!sec) {
      sec = document.createElement(grp.folded ? 'details' : 'div');
      sec.className = 'settings-group';
      sec.dataset.sgroup = String(gi);
      const title = `<h4 class="settings-group-title">${escapeHtml(grp.title)}</h4>`;
      sec.innerHTML = `${grp.folded ? `<summary>${title}</summary>` : title}${grp.description ? `<p class="helper-text settings-group-description">${escapeHtml(grp.description)}</p>` : ''}`;
      grid = document.createElement('div');
      grid.className = 'settings-grid';
      sec.appendChild(grid);
      groupsWrap.appendChild(sec);
    } else {
      grid = sec.querySelector('.settings-grid');
    }

    for (const it of present) {
      if (!grid.querySelector(`[data-skey="${it.key}"]`)) {
        grid.appendChild(createSettingRow(it));
      }
    }
  }

  // Update field values without clobbering the currently focused input!
  const active = document.activeElement;
  for (const input of els.monitorSettingsBody.querySelectorAll('[data-skey]')) {
    const key = input.dataset.skey;
    if (!confirmedKeys.has(key) && (input === active || input.contains(active))) continue;
    if (!Object.prototype.hasOwnProperty.call(settings, key)) continue;
    const raw = settings[key];
    const stype = input.dataset.stype;
    if (stype === 'check') {
      input.checked = raw === '1';
    } else if (stype === 'coord') {
      const n = Number(raw);
      input.value = Number.isFinite(n) ? (n / 10000).toFixed(4) : '0.0000';
    } else if (stype === 'calibrationPoint') {
      const parsed = parsePowerCalibrationValue(raw);
      const frequency = input.querySelector('[data-cal-frequency]');
      const fields = calibrationDutyFields(input);
      input.dataset.calFrequencyHz = parsed ? String(parsed.frequencyHz) : '';
      if (frequency) {
        frequency.value = parsed ? formatCalibrationFrequency(parsed.frequencyHz) : 'Error';
      }
      fields.forEach((field, index) => {
        field.value = parsed ? (parsed.duty[index] / 10).toFixed(1) : '';
      });
      setCalibrationValidity(input, Boolean(parsed) && calibrationDutyValid(parsed.duty));
    } else if (stype === 'squelchCalibrationPoint') {
      const parsed = parseSquelchCalibrationValue(raw);
      input.dataset.calFrequencyHz = parsed ? String(parsed.frequencyHz) : '';
      const frequency = input.querySelector('[data-sql-frequency]');
      if (frequency) frequency.value = parsed ? formatCalibrationFrequency(parsed.frequencyHz) : 'Error';
      const put = (name, value) => {
        const field = input.querySelector(`[data-sql-${name}]`);
        if (field) field.value = parsed ? String(value) : '';
      };
      put('rssi-open', parsed?.rssiOpen);
      put('rssi-close', parsed?.rssiClose);
      put('noise-open', parsed?.noiseOpen);
      put('noise-close', parsed?.noiseClose);
      put('glitch-open', parsed?.glitchOpen);
      put('glitch-close', parsed?.glitchClose);
      setSquelchCalibrationValidity(input, Boolean(parsed));
    } else {
      input.value = raw;
    }
  }

  if (els.monitorSettingsStatus) {
    els.monitorSettingsStatus.textContent = `${Object.keys(settings).length} live settings synced`;
  }
}

function handleMonitorSettings(settings) {
  markMonitorPacketSeen();
  const parsedRevision = /^\d+$/.test(settings.srev || '')
    ? Number(settings.srev)
    : Number.NaN;
  const revision = Number.isSafeInteger(parsedRevision) && parsedRevision <= 0xFFFFFFFF
    ? parsedRevision >>> 0
    : null;
  const parsedAckToken = /^\d+$/.test(settings.sack || '')
    ? Number(settings.sack)
    : Number.NaN;
  const ackToken = Number.isSafeInteger(parsedAckToken) && parsedAckToken <= 0xFFFFFFFF
    ? parsedAckToken >>> 0
    : null;
  const confirmedKeys = new Set();
  let aiDnsSaved = false;
  let amDnsSaved = false;
  const pending = monitor.settingInFlight;
  if (pending && revision !== null && ackToken === pending.token
      && revision !== pending.baseRevision) {
    confirmedKeys.add(pending.key);
    clearSettingAckTimer();
    monitor.settingInFlight = null;
    const dnsSetting = ['aidns', 'amdns'].includes(pending.key);
    const accepted = settings.sok !== '0'
      && (!dnsSetting || settings.sok === '1')
      && Object.prototype.hasOwnProperty.call(settings, pending.key)
      && settings[pending.key] === pending.value;
    if (!accepted) {
      setMonitorError(dnsSetting
        ? `${pending.key === 'amdns' ? 'AM DNS RX' : 'DNS RX'} was not confirmed as saved to flash. Check the setting or try again.`
        : `The radio refused the value of "${pending.key}"; its own value is shown again.`);
    } else if (pending.key === 'aidns') {
      aiDnsSaved = true;
    } else if (pending.key === 'amdns') {
      amDnsSaved = true;
    }
  }
  if (revision !== null) monitor.settingsRevision = revision;
  if (monitor.settingsResyncPending && revision !== null) {
    monitor.settingsResyncPending = false;
    clearSettingAckTimer();
  }
  monitor.lastSettings = { ...(monitor.lastSettings || {}), ...settings };
  renderRadioSettingsPanel(monitor.lastSettings, confirmedKeys);
  if (aiDnsSaved && els.monitorSettingsStatus) {
    els.monitorSettingsStatus.textContent = 'DNS RX level saved to flash and confirmed by the radio.';
  }
  if (amDnsSaved && els.monitorSettingsStatus) {
    els.monitorSettingsStatus.textContent = 'AM DNS RX level saved to flash and confirmed by the radio.';
  }
  pumpSettingQueue();
}

// --- WEB-17: 4x Nearest-Neighbor PNG Screenshot & 8 kHz 16-bit WAV Recorder ---
function saveMonitorPng() {
  if (!monitor.renderer || !monitor.hasFrame) return;
  const w = monitor.renderer.width;
  const h = monitor.renderer.height;
  const scale = 4;

  const srcCanvas = document.createElement('canvas');
  srcCanvas.width = w;
  srcCanvas.height = h;
  const srcCtx = srcCanvas.getContext('2d');
  const imgData = srcCtx.createImageData(w, h);
  imgData.data.set(monitor.renderer.fb);
  srcCtx.putImageData(imgData, 0, 0);

  const outCanvas = document.createElement('canvas');
  outCanvas.width = w * scale;
  outCanvas.height = h * scale;
  const outCtx = outCanvas.getContext('2d');
  outCtx.imageSmoothingEnabled = false;
  outCtx.drawImage(srcCanvas, 0, 0, outCanvas.width, outCanvas.height);

  const stamp = `${todayDateStamp()}-${nowTimeStamp().replace(/:/g, '')}`;
  outCanvas.toBlob((blob) => {
    if (!blob) return;
    const url = URL.createObjectURL(blob);
    triggerBlobDownload(url, `ultra62-screen-${stamp}.png`);
    setTimeout(() => URL.revokeObjectURL(url), 4000);
  }, 'image/png');
}

function buildWavBytes(chunks, totalSamples, sampleRate = 8000) {
  const dataLen = totalSamples * 2;
  const buf = new ArrayBuffer(44 + dataLen);
  const view = new DataView(buf);
  const writeStr = (off, s) => {
    for (let i = 0; i < s.length; i++) view.setUint8(off + i, s.charCodeAt(i));
  };
  writeStr(0, 'RIFF');
  view.setUint32(4, 36 + dataLen, true);
  writeStr(8, 'WAVE');
  writeStr(12, 'fmt ');
  view.setUint32(16, 16, true); // PCM chunk size
  view.setUint16(20, 1, true); // PCM format
  view.setUint16(22, 1, true); // mono
  view.setUint32(24, sampleRate, true);
  view.setUint32(28, sampleRate * 2, true); // byte rate
  view.setUint16(32, 2, true); // block align
  view.setUint16(34, 16, true); // bits per sample
  writeStr(36, 'data');
  view.setUint32(40, dataLen, true);

  const pcmOut = new Int16Array(buf, 44, totalSamples);
  let pos = 0;
  for (const chunk of chunks) {
    pcmOut.set(chunk, pos);
    pos += chunk.length;
  }
  return new Uint8Array(buf);
}

function toggleWavRecording() {
  if (!monitor.recording) {
    if (!monitor.connected) return;
    monitor.recording = true;
    monitor.recChunks = [];
    monitor.recSamples = 0;
    els.btnMonitorRec.textContent = 'Stop WAV (0s)';
    els.btnMonitorRec.setAttribute('aria-pressed', 'true');
    els.btnMonitorRec.classList.add('btn-rec-on');
  } else {
    monitor.recording = false;
    els.btnMonitorRec.textContent = 'Record WAV';
    els.btnMonitorRec.setAttribute('aria-pressed', 'false');
    els.btnMonitorRec.classList.remove('btn-rec-on');
    els.btnMonitorRec.disabled = !monitor.connected;
    if (monitor.recSamples > 0) {
      const wav = buildWavBytes(monitor.recChunks, monitor.recSamples, 8000);
      const stamp = `${todayDateStamp()}-${nowTimeStamp().replace(/:/g, '')}`;
      downloadBytes(wav, `ultra62-audio-${stamp}.wav`, 'audio/wav');
    }
    monitor.recChunks = [];
    monitor.recSamples = 0;
  }
}

function handleMonitorAudio(decoded) {
  if (!monitor.recording || !decoded?.pcmFloat32?.length) return;
  const src = decoded.pcmFloat32;
  const i16 = new Int16Array(src.length);
  for (let i = 0; i < src.length; i++) {
    const clamped = Math.max(-1, Math.min(1, src[i]));
    i16[i] = Math.round(clamped * 32767);
  }
  monitor.recChunks.push(i16);
  monitor.recSamples += i16.length;
  const secs = Math.floor(monitor.recSamples / 8000);
  if (els.btnMonitorRec) {
    els.btnMonitorRec.textContent = `Stop WAV (${secs}s)`;
  }
}

function handleMonitorStatus(st) {
  markMonitorPacketSeen();
  monitor.lastStatus = st;

  const freqHz = Number(st.f);
  els.monFreq.textContent = Number.isFinite(freqHz) && freqHz > 0
    ? `${formatFreqMhz(freqHz)} MHz`
    : '---.---- MHz';

  const chName = st.ch ? st.ch : (st.vm === '0' ? 'VFO Mode' : 'Memory Channel');
  const cn = Number(st.cn);
  els.monChannel.textContent = st.vm !== '0' && cn > 0 && st.ch ? `#${cn} \u00b7 ${chName}` : chName;

  const modeLetter = st.m || '';
  const modeName = MODE_LETTER_NAME[modeLetter] || modeLetter || '--';
  els.monModeBadge.textContent = modeName;

  if (els.monAiStats) {
    const show = modeLetter === 'F' && st.ai !== undefined;
    els.monAiStats.classList.toggle('hidden', !show);
    if (show) {
      const amProfile = st.aiam === '1';
      const fmState = els.monitorSettingsBody?.querySelector('[data-skey="aidnsrun"]');
      const amState = els.monitorSettingsBody?.querySelector('[data-skey="amdnsrun"]');
      if (fmState) fmState.value = amProfile ? (Number(monitor.lastSettings?.aidns) > 0 ? '1' : '0') : String(st.ai);
      if (amState) amState.value = amProfile ? String(st.ai) : (Number(monitor.lastSettings?.amdns) > 0 ? '1' : '0');
      const dnsState = ['off', amProfile ? 'waiting for AM' : 'waiting for FM', 'cleaning', 'stopped: too slow'][Number(st.ai)] || '—';
      const text = [`${amProfile ? 'AM DNS RX' : 'DNS RX'}: ${dnsState}`];
      const samples = Number(st.ais);
      if (samples > 0) {
        text.push(`${st.aiw}% processed`);
        text.push(`${Math.round(Number(st.aic) * 100 / samples)}% of samples changed`);
        const dry = Number(st.aid);
        const out = Number(st.aio);
        if (dry > 0 && out > 0) {
          text.push(`level ${(20 * Math.log10(out / dry)).toFixed(1)} dB`);
        }
        if (Number(st.ain) > 0) text.push(`${st.ain} frames`);
        if (Number(st.aim) > 0) text.push(`longest block ${st.aim} ms`);
      }
      els.monAiStats.textContent = text.join(' · ');
    } else els.monAiStats.textContent = '';
  }

  // Highlight active mode button
  for (const btn of els.monitorModeSwitcher.querySelectorAll('.mode-btn')) {
    btn.classList.toggle('active', btn.dataset.modeChar === modeLetter);
  }

  // RSSI meter (-130 dBm .. -50 dBm)
  const rssi = Number(st.r);
  if (Number.isFinite(rssi)) {
    const pct = Math.max(0, Math.min(100, ((rssi + 130) / 80) * 100));
    els.monRssiFill.style.width = `${pct.toFixed(0)}%`;
    els.monRssiText.textContent = `${rssi} dBm`;
  }

  // Fill raw BK4819 indicators when tuned to a calibration frequency.
  const rawRssi = Number(st.rr);
  const noise = Number(st.n);
  const glitch = Number(st.g);
  if (Number.isFinite(freqHz) && freqHz > 0
      && els.monitorSettingsBody) {
    for (const row of els.monitorSettingsBody.querySelectorAll('[data-stype="squelchCalibrationPoint"]')) {
      const rowHz = Number(row.dataset.calFrequencyHz);
      if (!Number.isFinite(rowHz) || Math.abs(rowHz - freqHz) > 25000) continue;
      const rssiField = row.querySelector('[data-sql-live-rssi]');
      const noiseField = row.querySelector('[data-sql-live-noise]');
      const glitchField = row.querySelector('[data-sql-live-glitch]');
      if (rssiField && Number.isFinite(rawRssi)) {
        rssiField.value = String(rawRssi);
      }
      if (noiseField && Number.isFinite(noise)) noiseField.value = String(noise);
      if (glitchField && Number.isFinite(glitch)) {
        glitchField.value = String(glitch);
      }
    }
  }

  // RX / TX / IDLE pill
  els.monitorRtxPill.classList.remove('pill-offline', 'pill-idle', 'pill-rx', 'pill-tx');
  if (st.tx === '1') {
    els.monitorRtxPill.textContent = 'TX';
    els.monitorRtxPill.classList.add('pill-tx');
  } else if (st.call === '1' || st.rx === '1') {
    els.monitorRtxPill.textContent = 'RX';
    els.monitorRtxPill.classList.add('pill-rx');
  } else {
    els.monitorRtxPill.textContent = 'IDLE';
    els.monitorRtxPill.classList.add('pill-idle');
  }

  renderMonitorCallDetails();

  // Log unique call transitions into the Live Call & APRS feed
  const activeCall = st.call === '1' || ((modeLetter === 'F' || modeLetter === 'M') && st.rx === '1');
  if (activeCall) {
    const sig = [modeLetter, st.f, st.src, st.dst, st.nac, st.dgid, st.slot, st.txt].join('|');
    if (sig !== monitor.lastCallSig) {
      monitor.lastCallSig = sig;
      const freqLabel = Number.isFinite(freqHz) && freqHz > 0 ? `${formatFreqMhz(freqHz)} MHz` : '';
      const parts = [modeName, freqLabel];
      if (st.ch) parts.push(st.ch);
      if (st.src || st.srcn) parts.push(`From: ${st.srcn ? `${st.srcn} (${st.src})` : st.src}`);
      if (st.dst || st.dstn) parts.push(`To: ${st.dstn ? `${st.dstn} (${st.dst})` : st.dst}`);
      if (st.nac) parts.push(`NAC 0x${st.nac}`);
      if (st.dgid !== undefined && modeLetter === 'Y') parts.push(`DG-ID ${st.dgid}`);
      if (st.slot) parts.push(`TS${st.slot}`);
      if (st.txt) parts.push(`"${st.txt}"`);
      if (st.enc === '1') parts.push('[ENC]');
      pushFeedEntry('call', parts.filter(Boolean).join(' \u00b7 '));
    }
  } else {
    monitor.lastCallSig = '';
  }
}

function handleMonitorInfo(info) {
  markMonitorPacketSeen();
  monitor.lastInfo = info;

  if (info.ver !== undefined) {
    updateMonitorVersionNotice(info.ver);
  }

  if (info.bat !== undefined) {
    const bat = Number(info.bat);
    els.monitorBatPill.textContent = Number.isFinite(bat) ? `BAT ${bat}%` : 'BAT --%';
    els.monitorBatPill.classList.remove('pill-muted', 'pill-bat-ok', 'pill-bat-warn', 'pill-bat-low');
    if (!Number.isFinite(bat)) els.monitorBatPill.classList.add('pill-muted');
    else if (bat >= 40) els.monitorBatPill.classList.add('pill-bat-ok');
    else if (bat >= 20) els.monitorBatPill.classList.add('pill-bat-warn');
    else els.monitorBatPill.classList.add('pill-bat-low');
  }

  if (info.sds) {
    const sdsKey = `${info.sdss || ''}|${info.sds}`;
    if (sdsKey !== monitor.lastSdsKey) {
      monitor.lastSdsKey = sdsKey;
      const from = info.sdsn ? `${info.sdsn} (${info.sdss})` : (info.sdss || 'Unknown');
      pushFeedEntry('sds', `From ${from}: ${info.sds}`);
    }
  }

  renderMonitorCallDetails();
}

function handleMonitorAprs({ frame }) {
  markMonitorPacketSeen();
  const decoded = decodeAx25Frame(frame);
  monitor.lastAprs = decoded;
  pushFeedEntry('aprs', decoded.formatted, { aprsSrc: decoded.src });
  renderMonitorCallDetails();
}

function handleMonitorFrame() {
  markMonitorPacketSeen();
  if (!monitor.hasFrame) {
    monitor.hasFrame = true;
    els.monitorCanvasOverlay.classList.add('hidden');
    if (els.btnMonitorPng) els.btnMonitorPng.disabled = false;
  }
}

function initMonitorObjects() {
  monitor.renderer = new RadioScreenRenderer(els.monitorCanvas);
  monitor.audioPlayer = new WebAudioPlayer({ muted: true, volume: 0.8 });

  monitor.client = new PclinkClient({
    baudRate: 115200,
    screenRenderer: monitor.renderer,
    audioPlayer: monitor.audioPlayer,
    onAudio: handleMonitorAudio,
    onStatus: handleMonitorStatus,
    onInfo: handleMonitorInfo,
    onSettings: handleMonitorSettings,
    onAprs: handleMonitorAprs,
    onDraw: handleMonitorFrame,
    onScreen: handleMonitorFrame,
    onLogLine: (line) => {
      const trimmed = line.trim();
      if (trimmed) pushFeedEntry('raw', trimmed);
    },
    onConnect: () => {
      monitor.connected = true;
      monitor.hasFrame = false;
      monitor.hasPacket = false;
      monitor.lastStatus = null;
      monitor.snapshotPending = null;
      monitor.snapshotError = '';
      monitor.lastSettings = null;
      monitor.settingsRevision = null;
      monitor.settingsQueue = [];
      monitor.settingInFlight = null;
      monitor.settingsResyncPending = false;
      monitor.settingsResyncRequestInFlight = false;
      clearSettingAckTimer();
      setMonitorError('');
      els.monitorCanvasOverlay.textContent = 'Connected \u2014 waiting for radio screen...';
      els.monitorCanvasOverlay.classList.remove('hidden');
      els.monitorRtxPill.textContent = 'IDLE';
      els.monitorRtxPill.className = 'status-pill pill-idle';
      updateMonitorControlsEnabled();
      renderMonitorFeed();
      startMonitorWatchdog();
      // Request immediate full screen + settings snapshot
      requestMonitorSnapshot(true, true);
    },
    onDisconnect: (err) => {
      if (els.monAiStats) {
        els.monAiStats.textContent = '';
        els.monAiStats.classList.add('hidden');
      }
      clearMonitorWatchdog();
      if (monitor.recording) toggleWavRecording();
      monitor.connected = false;
      monitor.hasFrame = false;
      monitor.hasPacket = false;
      monitor.lastStatus = null;
      monitor.snapshotPending = null;
      monitor.snapshotError = '';
      monitor.lastCallSig = '';
      monitor.lastInfo = null;
      monitor.lastSettings = null;
      monitor.settingsRevision = null;
      monitor.settingsQueue = [];
      monitor.settingInFlight = null;
      monitor.settingsResyncPending = false;
      monitor.settingsResyncRequestInFlight = false;
      clearSettingAckTimer();
      for (const t of monitor.settingsTimers.values()) clearTimeout(t);
      monitor.settingsTimers.clear();
      els.monitorCanvasOverlay.textContent = 'Connect your powered-on radio to mirror its screen live';
      els.monitorCanvasOverlay.classList.remove('hidden');
      els.btnMonitorConnect.title = '';
      els.monitorRtxPill.textContent = 'OFFLINE';
      els.monitorRtxPill.className = 'status-pill pill-offline';
      els.monitorBatPill.textContent = 'BAT --%';
      els.monitorBatPill.className = 'status-pill pill-muted';
      updateMonitorVersionNotice(null);
      renderRadioSettingsPanel(null);
      if (err) {
        setMonitorError(`Disconnected: ${formatSerialError(err)}`);
      }
      updateMonitorControlsEnabled();
    },
    onError: () => {
      // Transient UART framing/CRC noise is handled silently by demux resync
    },
  });
}

async function connectMonitor() {
  if (!state.serialSupported || state.busy || monitor.connected) return;
  setMonitorError('');
  setBusy(true);
  try {
    const port = await requestRadioPort();
    await monitor.client.connect(port);
  } catch (err) {
    if (err && err.name === 'NotFoundError') {
      setMonitorError('No COM port selected. If the cable is not in the list, turn on "Show all ports" and connect again.');
      return;
    }
    setMonitorError(formatSerialError(err));
  } finally {
    setBusy(false);
  }
}

async function disconnectMonitor() {
  if (!monitor.client || !monitor.connected) return;
  try {
    await monitor.client.disconnect();
  } catch (_) {
    // Ignore close errors
  }
}

async function toggleMonitorAudio() {
  monitor.audioEnabled = !monitor.audioEnabled;
  if (monitor.audioEnabled) {
    try {
      await monitor.audioPlayer.resume();
    } catch (_) {
      // Ignore if AudioContext cannot start
    }
    monitor.audioPlayer.setMuted(false);
    els.btnMonitorAudio.textContent = 'Audio: ON';
    els.btnMonitorAudio.setAttribute('aria-pressed', 'true');
    els.btnMonitorAudio.classList.add('btn-audio-on');
  } else {
    monitor.audioPlayer.setMuted(true);
    els.btnMonitorAudio.textContent = 'Audio: OFF';
    els.btnMonitorAudio.setAttribute('aria-pressed', 'false');
    els.btnMonitorAudio.classList.remove('btn-audio-on');
  }
}

// ---------------------------------------------------------------------------
// Initialization & Event Wiring
// ---------------------------------------------------------------------------
function init() {
  // Web Serial banner
  if (!state.serialSupported) {
    els.browserBanner.classList.remove('hidden');
    for (const btn of document.querySelectorAll('[data-serial-action]')) {
      btn.title = 'Requires desktop Chrome, Edge, or Opera with Web Serial support';
    }
    appendLog('Web Serial API not detected in this browser. Open in desktop Chrome, Edge, or Opera.');
  } else {
    appendLog('Ready. Put your Retevis C62 in Burn Mode to begin.');
  }

  // Tab navigation + URL hash routing
  for (const btn of [els.tabBtnFlash, els.tabBtnChannels, els.tabBtnMonitor]) {
    btn.addEventListener('click', () => switchTab(btn.dataset.tab, true));
  }
  // #zones opens the Channels & Zones tab at the Zones card
  const followHash = () => {
    switchTab(readTabFromHash(), false);
    if (window.location.hash.toLowerCase() === '#zones') {
      document.getElementById('zones-card')?.scrollIntoView({ behavior: 'smooth', block: 'start' });
    }
  };
  window.addEventListener('hashchange', followHash);
  for (const link of document.querySelectorAll('a[href="#zones"]')) {
    link.addEventListener('click', (e) => {
      if (window.location.hash.toLowerCase() === '#zones') {
        e.preventDefault();
        followHash();
      }
    });
  }

  // Quick disconnect monitor buttons in Flash & Channel Editor serial-lock bars
  els.btnFlashDisconnectMonitor.addEventListener('click', disconnectMonitor);
  els.btnChDisconnectMonitor.addEventListener('click', disconnectMonitor);

  // Sync "Show all ports" checkboxes (WEB-09)
  for (const chk of els.showAllPortsCheckboxes) {
    chk.addEventListener('change', () => {
      state.showAllPorts = Boolean(chk.checked);
      for (const other of els.showAllPortsCheckboxes) {
        other.checked = state.showAllPorts;
      }
    });
  }

  // --- Tab 1 Events ---
  for (const radio of els.variantRadios) {
    radio.addEventListener('change', () => {
      if (radio.checked) {
        state.selectedVariant = radio.value;
        updateVariantSelectionUI();
      }
    });
  }

  els.chkIncludeDsp.addEventListener('change', updateFlashPlanSummary);
  els.customFwInput.addEventListener('change', handleCustomFirmwareChange);
  els.channelsFileInput.addEventListener('change', handleChannelsFileChange);
  els.btnClearChannels.addEventListener('click', clearChannelsFile);
  els.restoreFileInput.addEventListener('change', handleRestoreFileChange);
  if (els.restoreSettingsInput) {
    els.restoreSettingsInput.addEventListener('change', handleRestoreSettingsFileChange);
  }

  els.btnBackup.addEventListener('click', runBackup);
  if (els.btnBackupCal) els.btnBackupCal.addEventListener('click', runQuickCalBackup);
  if (els.btnBackupSettings) els.btnBackupSettings.addEventListener('click', runSettingsBackup);
  els.btnRestore.addEventListener('click', runRestore);
  if (els.btnRestoreSettings) els.btnRestoreSettings.addEventListener('click', runSettingsRestore);
  els.btnFlash.addEventListener('click', runFlash);
  if (els.btnVerifyWrite) els.btnVerifyWrite.addEventListener('click', runVerifyWrite);

  els.btnCopyLog.addEventListener('click', async () => {
    try {
      await navigator.clipboard.writeText(els.activityLog.textContent || '');
      els.btnCopyLog.textContent = 'Copied!';
      setTimeout(() => { els.btnCopyLog.textContent = 'Copy Log'; }, 1500);
    } catch (_) {
      els.btnCopyLog.textContent = 'Copy failed';
      setTimeout(() => { els.btnCopyLog.textContent = 'Copy Log'; }, 1500);
    }
  });
  els.btnClearLog.addEventListener('click', clearLog);

  // --- Tab 2 Events (Channel Editor) ---
  // WEB-01: Restore from localStorage if present, else start empty (never silently load example)
  chState.model = loadSavedChannelModel();

  els.chTableBody.addEventListener('input', handleChannelTableEvent);
  els.chTableBody.addEventListener('change', handleChannelTableEvent);
  els.chTableBody.addEventListener('click', handleChannelTableClick);

  els.btnChLoadSample.addEventListener('click', () => {
    if (modelIsNonEmpty(chState.model)) {
      if (!window.confirm('Loading the example list will replace your current channels and contacts. Continue?')) {
        return;
      }
    }
    saveUndoSnapshot();
    chState.model = cloneChannelModel(SAMPLE_CHANNEL_LIST);
    renderAllChannelEditor();
    showChResultWithUndo(
      'success',
      '<div class="result-title">Example Channel List Loaded</div><div>Edit frequencies and tones for your region and licence before transmitting.</div>'
    );
  });

  if (els.btnChReadRadio) {
    els.btnChReadRadio.addEventListener('click', runChannelListRead);
  }

  els.chImportInput.addEventListener('change', handleChannelImport);

  if (els.btnChApplyBandPower) {
    els.btnChApplyBandPower.addEventListener('click', applyBandPowerToChannels);
  }

  els.btnChAdd.addEventListener('click', () => {
    hideResult(els.chResult);
    const n = chState.model.channels.length + 1;
    chState.model.channels.push({
      name: `Channel ${n}`,
      mode: OPMODE.FM,
      rxHz: 146520000,
      txHz: 146520000,
      bw: 25000,
      power: 50,
      rxOnly: false,
      rxTone: '',
      txTone: '',
      dmrKey: '',
      dmrKeyId: 1,
      dmrTg: 0,
      dmrCc: null,
      dmrTs: 0,
      dmrPrivate: false,
      nxdnRan: null,
      nxdnTg: 0,
      nxdnLcn: 0,
      nac: null,
      p25Site: false,
      siteIndex: null,
      siteCcs: [],
      dgId: 0,
      txDgId: 0,
    });
    renderChannelsTable();
  });

  // WEB-11: Sort channels by Name / Freq / Mode
  if (els.chSortSelect) {
    els.chSortSelect.addEventListener('change', () => {
      const by = els.chSortSelect.value;
      els.chSortSelect.value = '';
      if (!by || chState.model.channels.length < 2) return;
      saveUndoSnapshot();
      chState.model.channels.sort((a, b) => {
        if (by === 'name') return String(a.name || '').localeCompare(String(b.name || ''), undefined, { numeric: true, sensitivity: 'base' });
        if (by === 'freq') return (a.rxHz - b.rxHz) || String(a.name || '').localeCompare(String(b.name || ''));
        if (by === 'mode') return (a.mode - b.mode) || (a.rxHz - b.rxHz);
        return 0;
      });
      renderChannelsTable();
      showChResultWithUndo('success', `<div class="result-title">Sorted channels by ${escapeHtml(by)}</div>`);
    });
  }

  els.btnChClear.addEventListener('click', () => {
    if (modelIsNonEmpty(chState.model) && !window.confirm('Clear all channels and contact names from the editor?')) {
      return;
    }
    saveUndoSnapshot();
    chState.model = createEmptyModel();
    renderAllChannelEditor();
    showChResultWithUndo('success', '<div class="result-title">Channel list cleared</div>');
  });

  // Contact table add/edit/delete handlers
  els.btnAddP25Tg.addEventListener('click', () => {
    const used = new Set(chState.model.p25Tgs.map((t) => `${t.tgid}:${t.sysId || 0}`));
    let nextId = 100;
    while (used.has(`${nextId}:0`)) nextId++;
    chState.model.p25Tgs.push({
      tgid: nextId,
      alias: `TG ${nextId}`,
      allow: true,
      block: false,
      save: false,
      priority: 0,
      nac: 0,
      sysId: 0,
    });
    renderContactTables();
  });

  els.btnAddDmrId.addEventListener('click', () => {
    const used = new Set(chState.model.dmrContacts.map((c) => c.id));
    let nextId = 91;
    while (used.has(nextId)) nextId++;
    chState.model.dmrContacts.push({ id: nextId, name: `DMR ${nextId}`, private: false, block: false, priority: 0 });
    renderContactTables();
  });

  els.btnAddNxdnId.addEventListener('click', () => {
    const used = new Set(chState.model.nxdnContacts.map((c) => c.id));
    let nextId = 100;
    while (used.has(nextId)) nextId++;
    chState.model.nxdnContacts.push({ id: nextId, name: `NXDN ${nextId}` });
    renderContactTables();
  });

  els.btnAddTetraId.addEventListener('click', () => {
    const used = new Set(chState.model.tetraIds.map((t) => t.ssi));
    let nextSsi = 1001;
    while (used.has(nextSsi)) nextSsi++;
    chState.model.tetraIds.push({ ssi: nextSsi, name: `Group ${nextSsi}`, mask: 0, priority: 0 });
    renderContactTables();
  });

  // P25 TG edits & delete
  const onP25TgChange = (e) => {
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    const item = chState.model.p25Tgs[Number(tr.dataset.idx)];
    if (!item) return;
    const f = e.target.dataset.cfield;
    if (f === 'tgid') item.tgid = Number(e.target.value);
    else if (f === 'alias') item.alias = e.target.value;
    else if (f === 'sysId') {
      const raw = e.target.value.trim().replace(/^0x/i, '');
      item.sysId = raw === '' ? 0 : (/^[0-9a-fA-F]{1,4}$/.test(raw) ? parseInt(raw, 16) : NaN);
    }
    else if (f === 'priority') item.priority = Number(e.target.value);
    else if (f === 'allow') item.allow = e.target.checked;
    else if (f === 'block') item.block = e.target.checked;
    else if (f === 'save') item.save = e.target.checked;
    updateChannelCompileStatus();
  };
  els.p25TgBody.addEventListener('input', onP25TgChange);
  els.p25TgBody.addEventListener('change', onP25TgChange);
  els.p25TgBody.addEventListener('click', (e) => {
    if (!e.target.closest('[data-cdel="p25tg"]')) return;
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    chState.model.p25Tgs.splice(Number(tr.dataset.idx), 1);
    renderContactTables();
  });

  // DMR / NXDN contact edits & delete
  const onDmrNxdnChange = (e) => {
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    const list = tr.dataset.kind === 'dmr' ? chState.model.dmrContacts : chState.model.nxdnContacts;
    const item = list[Number(tr.dataset.idx)];
    if (!item) return;
    const f = e.target.dataset.cfield;
    if (f === 'id') item.id = Number(e.target.value);
    else if (f === 'name') item.name = e.target.value;
    else if (f === 'private') item.private = e.target.checked;
    else if (f === 'block') item.block = e.target.checked;
    else if (f === 'priority') item.priority = Number(e.target.value);
    updateChannelCompileStatus();
  };
  els.dmrNxdnBody.addEventListener('input', onDmrNxdnChange);
  els.dmrNxdnBody.addEventListener('change', onDmrNxdnChange);
  els.dmrNxdnBody.addEventListener('click', (e) => {
    if (!e.target.closest('[data-cdel="dmrnxdn"]')) return;
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    const list = tr.dataset.kind === 'dmr' ? chState.model.dmrContacts : chState.model.nxdnContacts;
    list.splice(Number(tr.dataset.idx), 1);
    renderContactTables();
  });

  // TETRA ID edits & delete
  const onTetraChange = (e) => {
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    const item = chState.model.tetraIds[Number(tr.dataset.idx)];
    if (!item) return;
    const f = e.target.dataset.cfield;
    if (f === 'ssi') item.ssi = Number(e.target.value);
    else if (f === 'name') item.name = e.target.value;
    else if (f === 'priority') item.priority = Number(e.target.value);
    else if (f === 'alarm') {
      item.mask = e.target.checked
        ? ((item.mask | TF_ALARM) >>> 0)
        : ((item.mask & ~TF_ALARM) >>> 0);
    }
    updateChannelCompileStatus();
  };
  els.tetraIdBody.addEventListener('input', onTetraChange);
  els.tetraIdBody.addEventListener('change', onTetraChange);
  els.tetraIdBody.addEventListener('click', (e) => {
    if (!e.target.closest('[data-cdel="tetraid"]')) return;
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    chState.model.tetraIds.splice(Number(tr.dataset.idx), 1);
    renderContactTables();
  });

  // Channel Editor bottom actions
  els.btnChFlash.addEventListener('click', runChannelListFlash);

  els.btnChDownloadBin.addEventListener('click', () => {
    if (!chState.compiledBytes) return;
    downloadBytes(chState.compiledBytes, 'channels.bin', 'application/octet-stream');
  });

  els.btnChDownloadH.addEventListener('click', () => {
    if (!chState.compiledBytes) return;
    try {
      const text = exportChannelListHeader(buildNormalizedChannelModel());
      downloadBytes(text, 'channels.h', 'text/plain;charset=utf-8');
    } catch (err) {
      showResult(els.chResult, 'error', `<div class="result-title">Export Error</div><div>${escapeHtml(err.message)}</div>`);
    }
  });

  if (els.btnChExportCsv) {
    els.btnChExportCsv.addEventListener('click', () => {
      if (!chState.model || chState.model.channels.length === 0) return;
      const csv = exportChirpCsv(chState.model);
      downloadBytes(csv, `ultra62-channels-${todayDateStamp()}.csv`, 'text/csv;charset=utf-8');
    });
  }

  els.btnChUseInFlash.addEventListener('click', () => {
    if (!chState.compiledBytes) return;
    const copy = new Uint8Array(chState.compiledBytes);
    setFlashTabChannelsBinary('channels.bin', copy, 'from Channel Editor');
    els.channelsDetails.open = true;
    switchTab('flash', true);
    els.channelsDetails.scrollIntoView({ behavior: 'smooth', block: 'center' });
  });

  // --- Tab 3 Events (Live Monitor) ---
  initMonitorObjects();

  els.btnMonitorConnect.addEventListener('click', () => {
    if (monitor.connected) disconnectMonitor();
    else connectMonitor();
  });

  els.btnMonitorAudio.addEventListener('click', toggleMonitorAudio);
  if (els.btnMonitorRec) els.btnMonitorRec.addEventListener('click', toggleWavRecording);
  if (els.btnMonitorPng) els.btnMonitorPng.addEventListener('click', saveMonitorPng);

  els.monitorVolume.addEventListener('input', () => {
    const vol = Number(els.monitorVolume.value) / 100;
    monitor.audioPlayer.setVolume(vol);
  });

  els.btnMonitorRefresh.addEventListener('click', () => {
    if (!monitor.connected) return;
    monitor.client.requestScreen().catch((err) => setMonitorError(formatSerialError(err)));
  });

  els.monitorModeSwitcher.addEventListener('click', (e) => {
    const btn = e.target.closest('.mode-btn[data-mode-char]');
    if (!btn || !monitor.connected) return;
    monitor.client.setMode(btn.dataset.modeChar).catch((err) => setMonitorError(formatSerialError(err)));
  });

  // WEB-07: Side toggle latch + pointerdown/pointerup >= 600 ms touch/pointer long-press
  const sideBtnEl = els.monitorKeypad.querySelector('.kp-btn[data-key="side"]');
  const setSideLatch = (on) => {
    monitor.sideLatched = Boolean(on);
    if (sideBtnEl) sideBtnEl.classList.toggle('latched', monitor.sideLatched);
  };

  const fireVirtualKey = (key, longPress) => {
    if (!monitor.connected) return;
    if (key === 'side' && !longPress) {
      if (monitor.sideLatched) {
        setSideLatch(false);
        monitor.client.pressKey('side', false).catch((err) => setMonitorError(formatSerialError(err)));
      } else {
        setSideLatch(true);
      }
      return;
    }
    const spec = monitor.sideLatched && key !== 'side' ? `side+${key}` : key;
    if (monitor.sideLatched) setSideLatch(false);
    monitor.client.pressKey(spec, longPress).catch((err) => setMonitorError(formatSerialError(err)));
  };

  let kpHoldTimer = null;
  let kpHoldFired = false;
  let kpHoldBtn = null;

  const cancelKpHold = () => {
    if (kpHoldTimer) {
      clearTimeout(kpHoldTimer);
      kpHoldTimer = null;
    }
    kpHoldBtn = null;
  };

  els.monitorKeypad.addEventListener('pointerdown', (e) => {
    const btn = e.target.closest('.kp-btn[data-key]');
    if (!btn || btn.disabled || !monitor.connected) return;
    cancelKpHold();
    kpHoldFired = false;
    kpHoldBtn = btn;
    kpHoldTimer = setTimeout(() => {
      kpHoldTimer = null;
      if (kpHoldBtn === btn && monitor.connected) {
        kpHoldFired = true;
        fireVirtualKey(btn.dataset.key, true);
      }
    }, 600);
  });

  els.monitorKeypad.addEventListener('pointerup', () => cancelKpHold());
  els.monitorKeypad.addEventListener('pointercancel', () => cancelKpHold());
  els.monitorKeypad.addEventListener('pointerleave', () => cancelKpHold());

  els.monitorKeypad.addEventListener('click', (e) => {
    const btn = e.target.closest('.kp-btn[data-key]');
    if (!btn || !monitor.connected) return;
    if (kpHoldFired) {
      kpHoldFired = false;
      return;
    }
    fireVirtualKey(btn.dataset.key, e.shiftKey);
  });

  // WEB-06: Live Radio Settings event delegation
  if (els.monitorSettingsBody) {
    const onSettingEdit = (e, immediate) => {
      const el = e.target.closest('[data-skey]');
      if (!el || !monitor.connected) return;
      const key = el.dataset.skey;
      const stype = el.dataset.stype;
      if (stype === 'check') {
        sendSettingDebounced(key, el.checked ? '1' : '0', true);
      } else if (stype === 'select') {
        sendSettingDebounced(key, el.value, true);
      } else if (stype === 'readonly' || stype === 'status') {
        return;
      } else if (stype === 'coord') {
        const deg = parseFloat(el.value);
        if (Number.isFinite(deg)) {
          sendSettingDebounced(key, String(Math.round(deg * 10000)), immediate);
        }
      } else if (stype === 'number') {
        const raw = el.value.trim();
        if (raw !== '' && /^-?\d+$/.test(raw)) {
          sendSettingDebounced(key, raw, immediate);
        }
      } else if (stype === 'calibrationPoint') {
        const frequencyHz = el.dataset.calFrequencyHz || '';
        const duty = readCalibrationDuty(el);
        const valid = /^[1-9]\d*$/.test(frequencyHz) && calibrationDutyValid(duty);
        setCalibrationValidity(el, valid);
        if (valid && immediate) {
          sendSettingDebounced(key, `${frequencyHz}:${duty.join(',')}`, true);
        }
      } else if (stype === 'squelchCalibrationPoint') {
        const value = readSquelchCalibration(el);
        const valid = squelchCalibrationValid(value);
        setSquelchCalibrationValidity(el, valid);
        if (valid && immediate) {
          sendSettingDebounced(key, formatSquelchCalibration(value), true);
        }
      } else {
        sendSettingDebounced(key, el.value, immediate);
      }
    };
    els.monitorSettingsBody.addEventListener('input', (e) => onSettingEdit(e, false));
    els.monitorSettingsBody.addEventListener('change', (e) => onSettingEdit(e, true));
    els.monitorSettingsBody.addEventListener('click', (e) => {
      const button = e.target.closest('[data-aidns-activate]');
      if (!monitor.connected || !button) return;
      const key = button.dataset.aidnsActivate;
      if (!['aidns', 'amdns'].includes(key)) return;
      const control = els.monitorSettingsBody.querySelector(`[data-skey="${key}"]`);
      if (control) sendSettingDebounced(key, control.value, true);
    });
  }

  const setFeedFilter = (filter) => {
    monitor.filter = filter;
    els.btnFeedCalls.classList.toggle('active', filter === 'calls');
    els.btnFeedRaw.classList.toggle('active', filter === 'all');
    renderMonitorFeed();
  };
  els.btnFeedCalls.addEventListener('click', () => setFeedFilter('calls'));
  els.btnFeedRaw.addEventListener('click', () => setFeedFilter('all'));

  els.btnFeedClear.addEventListener('click', () => {
    monitor.feed = [];
    renderMonitorFeed();
  });

  els.btnFeedSave.addEventListener('click', () => {
    const items = monitor.filter === 'all'
      ? monitor.feed
      : monitor.feed.filter((item) => item.kind !== 'raw');
    const text = items
      .map((item) => `[${item.iso || item.time}] [${item.kind.toUpperCase()}] ${item.text}`)
      .join('\n');
    downloadBytes(text || 'No log entries recorded.\n', `ultra62-monitor-${todayDateStamp()}.txt`, 'text/plain;charset=utf-8');
  });

  if (els.btnFeedCsv) {
    els.btnFeedCsv.addEventListener('click', () => {
      const items = monitor.filter === 'all'
        ? monitor.feed
        : monitor.feed.filter((item) => item.kind !== 'raw');
      const lines = ['timestamp,kind,text'];
      for (const item of items) {
        lines.push([item.iso || item.time, item.kind, item.text].map(csvCell).join(','));
      }
      downloadBytes(`${lines.join('\r\n')}\r\n`, `ultra62-monitor-${todayDateStamp()}.csv`, 'text/csv;charset=utf-8');
    });
  }

  // Initial renders
  renderAllChannelEditor();
  initZoneEditor();
  followHash();
  updateVariantSelectionUI();
  updateMonitorControlsEnabled();
  updateActionButtons();
  loadManifest();
}

init();
