import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { fmtSize } from '../../utils/format';

function toFormBody(fields) {
  const params = new URLSearchParams();
  Object.entries(fields).forEach(([k, v]) => {
    if (v !== undefined && v !== null) {
      params.append(k, String(v));
    }
  });
  return params.toString();
}

async function parseJsonSafe(res) {
  try {
    return await res.json();
  } catch {
    return { ok: false, error: `Erro HTTP ${res.status}` };
  }
}

function isSystemSaveDir(titleId) {
  const id = String(titleId || '').trim().toLowerCase();
  return !id || id.startsWith('sce_');
}

function safeFmtSize(bytes) {
  return typeof bytes === 'number' && Number.isFinite(bytes) && bytes >= 0
    ? fmtSize(bytes)
    : '—';
}

function fmtDate(val) {
  if (val === undefined || val === null || val === '') return '—';
  let d;
  if (typeof val === 'number') {
    d = new Date(val < 1e12 ? val * 1000 : val);
  } else if (/^\d+$/.test(String(val).trim())) {
    const n = Number(val);
    d = new Date(n < 1e12 ? n * 1000 : n);
  } else {
    d = new Date(val);
  }
  if (Number.isNaN(d.getTime())) return String(val);
  return d.toLocaleString('pt-BR', {
    day: '2-digit',
    month: '2-digit',
    year: 'numeric',
    hour: '2-digit',
    minute: '2-digit',
  });
}

function fmtAppVer(ver) {
  const s = String(ver || '').trim();
  if (!s) return '—';
  return /^v/i.test(s) ? s : `v${s}`;
}

function getKeystoneInfo(item) {
  if (!item) return { label: '—', cls: '' };
  if (item.decrypted === false) return { label: 'Raw PFS', cls: 'warn' };
  if (item.has_keystone === true) return { label: 'OK', cls: 'ok' };
  if (item.has_keystone === false) return { label: 'Ausente', cls: 'err' };
  return { label: '—', cls: '' };
}

function KeystoneBadge({ item }) {
  const info = getKeystoneInfo(item);
  return <span className={`om-pill ${info.cls}`}>{info.label}</span>;
}

function versionLabel(v) {
  const parts = [fmtDate(v.created_at), safeFmtSize(v.size_bytes)];
  const appVer = fmtAppVer(v.app_ver);
  if (appVer !== '—') parts.push(`APP ${appVer}`);
  const ks = getKeystoneInfo(v);
  if (ks.label !== '—') parts.push(`Keystone: ${ks.label}`);
  if (v.source_console) parts.push(`Origem: ${v.source_console}`);
  return parts.join(' • ');
}

function formatVersionId(v) {
  if (!v) return '';
  return String(v.id ?? v.version ?? '');
}

export function SavesTab({
  lib,
  status,
  onTabChange,
  onLoadFiles,
  onAutoBackupToggle,
  showToast,
  onRefresh,
}) {
  const notify = useCallback((msg) => {
    if (typeof showToast === 'function') showToast(msg);
  }, [showToast]);

  // Card 1: Auto-Sync config state
  const [configOpen, setConfigOpen] = useState(true);
  const [cfgLoading, setCfgLoading] = useState(false);
  const [cfgSaving, setCfgSaving] = useState(false);
  const [healthTesting, setHealthTesting] = useState(false);
  const [healthState, setHealthState] = useState('untested'); // 'untested' | 'online' | 'offline'
  const [healthDetail, setHealthDetail] = useState('');
  const [helperOnline, setHelperOnline] = useState(null); // null | true | false
  const [pfsNative, setPfsNative] = useState(null); // null | true | false

  const [serverIp, setServerIp] = useState('');
  const [serverPort, setServerPort] = useState('8095');
  const [consoleName, setConsoleName] = useState('');
  const [apiToken, setApiToken] = useState('');
  const [hasToken, setHasToken] = useState(false);
  const [clearToken, setClearToken] = useState(false);
  const [pollInterval, setPollInterval] = useState('10');
  const [socketTimeout, setSocketTimeout] = useState('15');
  const [enabled, setEnabled] = useState(false);
  const [meta, setMeta] = useState({ last_sync_ts: null, last_error: '', last_status: '' });

  // Card 2: Local backup busy state, slot choice & last result keyed by "user:title_id"
  const [hideSystemDirs, setHideSystemDirs] = useState(true);
  const [backupBusyKey, setBackupBusyKey] = useState('');
  const [backupResults, setBackupResults] = useState({});
  const [selectedSlots, setSelectedSlots] = useState({});

  // Card 3: Remote saves & restore state
  const [remoteLoading, setRemoteLoading] = useState(false);
  const [remoteLoaded, setRemoteLoaded] = useState(false);
  const [remoteSaves, setRemoteSaves] = useState([]);
  const [remoteError, setRemoteError] = useState('');

  const [selectedGame, setSelectedGame] = useState(null); // { title_id, game_name }
  const [versionsLoading, setVersionsLoading] = useState(false);
  const [versionsError, setVersionsError] = useState('');
  const [versionsList, setVersionsList] = useState([]);
  const [selectedVersion, setSelectedVersion] = useState('');

  const [targetUserMode, setTargetUserMode] = useState(''); // user id or '__custom__'
  const [customUser, setCustomUser] = useState('');
  const [targetDirName, setTargetDirName] = useState('');
  const [autoResign, setAutoResign] = useState(true);
  const [resignAid, setResignAid] = useState('');

  const [restoring, setRestoring] = useState(false);
  const [restoreError, setRestoreError] = useState('');
  const [overwritePrompt, setOverwritePrompt] = useState(null); // { title_id, user, version, auto_resign, resign_aid, message }
  const [deletePrompt, setDeletePrompt] = useState(null); // { title_id, game_name, version }
  const [deleting, setDeleting] = useState(false);

  const versionsReqRef = useRef(0);
  const restoreReqRef = useRef(0);
  const remoteReqRef = useRef(0);
  const healthReqRef = useRef(0);
  const userSelectionManualRef = useRef(false);
  const mountedRef = useRef(true);

  useEffect(() => {
    mountedRef.current = true;
    return () => {
      mountedRef.current = false;
    };
  }, []);

  const localUsers = useMemo(() => {
    const seen = new Set();
    const out = [];
    for (const u of lib?.users || []) {
      const uid = String(u?.user || '').trim();
      if (!uid || seen.has(uid)) continue;
      seen.add(uid);
      out.push({ user: uid, user_name: u.user_name || uid });
    }
    for (const s of lib?.saves || []) {
      const uid = String(s.user || '').trim();
      if (!uid || seen.has(uid)) continue;
      seen.add(uid);
      out.push({ user: uid, user_name: s.user_name || uid });
    }
    return out;
  }, [lib?.users, lib?.saves]);

  // Keep target user selector initialized sensibly
  useEffect(() => {
    if (localUsers.length === 0) {
      if (!userSelectionManualRef.current && targetUserMode !== '__custom__') {
        setTargetUserMode('__custom__');
      }
      return;
    }
    if (!targetUserMode || (targetUserMode === '__custom__' && !userSelectionManualRef.current)) {
      setTargetUserMode(localUsers[0].user);
    } else if (
      targetUserMode !== '__custom__' &&
      !localUsers.some((u) => u.user === targetUserMode)
    ) {
      userSelectionManualRef.current = false;
      setTargetUserMode(localUsers[0].user);
    }
  }, [localUsers, targetUserMode]);

  const applyConfigMeta = useCallback((d) => {
    if (!d) return;
    if ('has_token' in d) setHasToken(Boolean(d.has_token));
    setMeta({
      last_sync_ts: d.last_sync_ts || null,
      last_error: d.last_error || '',
      last_status: d.last_status || '',
    });
  }, []);

  const applyConfig = useCallback((d) => {
    if (!d) return;
    setServerIp(d.server_ip || '');
    setServerPort(d.server_port ? String(d.server_port) : '8095');
    setConsoleName(d.console_name || '');
    setClearToken(false);
    setPollInterval(d.poll_interval_sec ? String(d.poll_interval_sec) : '10');
    setSocketTimeout(d.socket_timeout_sec ? String(d.socket_timeout_sec) : '15');
    setEnabled(Boolean(d.enabled));
    applyConfigMeta(d);
  }, [applyConfigMeta]);

  const fetchConfig = useCallback(async (silent = true, metaOnly = false) => {
    if (!silent && mountedRef.current) setCfgLoading(true);
    try {
      const r = await fetch('/api/autosync/config', { cache: 'no-store' });
      const d = await parseJsonSafe(r);
      if (!mountedRef.current) return;
      if (r.ok && d.ok !== false) {
        if (metaOnly) applyConfigMeta(d);
        else applyConfig(d);
      } else if (!silent) {
        notify(d.error || 'Falha ao carregar configuração Auto-Sync');
      }
    } catch {
      if (mountedRef.current && !silent) notify('Erro de rede ao carregar configuração Auto-Sync');
    } finally {
      if (mountedRef.current && !silent) setCfgLoading(false);
    }
  }, [applyConfig, applyConfigMeta, notify]);

  const fetchRemote = useCallback(async (silent = false) => {
    const reqId = ++remoteReqRef.current;
    if (mountedRef.current) {
      setRemoteLoading(true);
      setRemoteError('');
    }
    try {
      const r = await fetch('/api/autosync/remote', { cache: 'no-store' });
      const d = await parseJsonSafe(r);
      if (!mountedRef.current || reqId !== remoteReqRef.current) return;
      if (r.ok && d.ok) {
        const titles = Array.isArray(d.saves?.titles) ? d.saves.titles : (Array.isArray(d.saves) ? d.saves : []);
        setRemoteSaves(titles);
        setRemoteLoaded(true);
      } else {
        const msg = d.error || 'Não foi possível consultar backups remotos';
        setRemoteError(msg);
        setRemoteLoaded(true);
        if (!silent) notify(msg);
      }
    } catch {
      if (!mountedRef.current || reqId !== remoteReqRef.current) return;
      const msg = 'Servidor Auto-Sync inacessível ou offline';
      setRemoteError(msg);
      setRemoteLoaded(true);
      if (!silent) notify(msg);
    } finally {
      if (mountedRef.current && reqId === remoteReqRef.current) {
        setRemoteLoading(false);
      }
    }
  }, [notify]);

  useEffect(() => {
    fetchConfig(true, false);
    fetchRemote(true);
  }, [fetchConfig, fetchRemote]);

  const handleTestConnection = async () => {
    const reqId = ++healthReqRef.current;
    setHealthTesting(true);
    setHealthDetail('');
    try {
      const r = await fetch('/api/autosync/health', { cache: 'no-store' });
      const d = await parseJsonSafe(r);
      if (!mountedRef.current || reqId !== healthReqRef.current) return;
      if (typeof d.pfs_native === 'boolean') {
        setPfsNative(d.pfs_native);
      }
      if (typeof d.helper_online === 'boolean') {
        setHelperOnline(d.helper_online);
      }
      if (r.ok && d.ok && d.reachable) {
        setHealthState('online');
        const target = d.server_ip ? `${d.server_ip}:${d.server_port || serverPort}` : '';
        setHealthDetail(target ? `Conectado em ${target}` : 'Conectado');
        notify(target ? `Auto-Sync online (${target})` : 'Servidor Auto-Sync online');
      } else {
        setHealthState('offline');
        const err = d.error || 'Servidor não respondeu';
        setHealthDetail(err);
        notify(`Auto-Sync offline: ${err}`);
      }
    } catch {
      if (!mountedRef.current || reqId !== healthReqRef.current) return;
      setHealthState('offline');
      setHealthDetail('Falha de rede ao testar conexão');
      notify('Falha de rede ao testar conexão com Auto-Sync');
    } finally {
      if (mountedRef.current && reqId === healthReqRef.current) {
        setHealthTesting(false);
      }
    }
  };

  const handleSaveConfig = async (e) => {
    e.preventDefault();
    const trimmedIp = serverIp.trim();
    const trimmedConsole = consoleName.trim();
    const portNum = Number(serverPort);
    const pollNum = Number(pollInterval);
    const timeoutNum = Number(socketTimeout);

    if (!trimmedIp || /\s/.test(trimmedIp)) {
      notify('Informe um IP ou host válido (sem espaços)');
      return;
    }
    if (!trimmedConsole) {
      notify('Informe o nome do console');
      return;
    }
    if (!Number.isInteger(portNum) || portNum < 1 || portNum > 65535) {
      notify('Informe uma porta válida (1–65535)');
      return;
    }
    if (!Number.isInteger(pollNum) || pollNum < 3 || pollNum > 3600) {
      notify('Intervalo deve ser um número inteiro entre 3 e 3600 segundos');
      return;
    }
    if (!Number.isInteger(timeoutNum) || timeoutNum < 2 || timeoutNum > 120) {
      notify('Timeout deve ser um número inteiro entre 2 e 120 segundos');
      return;
    }

    const typedToken = apiToken.trim();
    const keepToken = typedToken.length === 0 && hasToken && !clearToken ? '1' : '0';

    healthReqRef.current += 1;
    setHealthTesting(false);
    setCfgSaving(true);
    try {
      const r = await fetch('/api/autosync/config', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: toFormBody({
          server_ip: trimmedIp,
          server_port: portNum,
          console_name: trimmedConsole,
          api_token: typedToken,
          keep_token: keepToken,
          poll_interval_sec: pollNum,
          socket_timeout_sec: timeoutNum,
          enabled: enabled ? '1' : '0',
        }),
      });
      const d = await parseJsonSafe(r);
      if (!mountedRef.current) return;
      if (r.ok && d.ok) {
        applyConfig(d);
        setApiToken('');
        healthReqRef.current += 1;
        setHealthState('untested');
        setHealthDetail('');
        notify('Configuração Auto-Sync salva!');
      } else {
        notify(d.error || 'Erro ao salvar configuração');
      }
    } catch {
      if (mountedRef.current) notify('Erro de rede ao salvar configuração');
    } finally {
      if (mountedRef.current) setCfgSaving(false);
    }
  };

  const handleBackupLan = async (saveRow, explicitDirName = '', { keepBusy = false, refreshAfter = true } = {}) => {
    const key = `${saveRow.user}:${saveRow.title_id}`;
    const slots = Array.isArray(saveRow.slots) ? saveRow.slots : [];
    const chosenSlot = explicitDirName || selectedSlots[key] || (slots.length > 0 ? slots[0] : '');
    if (!keepBusy) setBackupBusyKey(key);
    let result = { ok: false, fatal: false };
    try {
      const r = await fetch('/api/autosync/backup', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: toFormBody({
          user: saveRow.user,
          title_id: saveRow.title_id,
          dir_name: chosenSlot,
          force: '0',
        }),
      });
      const d = await parseJsonSafe(r);
      if (!mountedRef.current) return { ok: false, fatal: true };
      if (r.status === 409) {
        notify(d.error || `Jogo ${saveRow.title_id} em execução! Feche o jogo antes de fazer backup.`);
        result = { ok: false, fatal: true };
      } else if (r.ok && d.ok) {
        const st = String(d.status || '').toLowerCase();
        const isUnchanged = st.includes('unchanged') || st.includes('noop') || st.includes('skip') || st.includes('sem');
        const modeTag = d.decrypted ? 'descriptografado' : 'Raw PFS';
        setBackupResults((prev) => ({
          ...prev,
          [key]: isUnchanged ? 'unchanged' : (d.decrypted ? 'stored_dec' : 'stored'),
        }));
        const slotSuffix = chosenSlot ? ` [${chosenSlot}]` : '';
        if (isUnchanged) {
          notify(`Sem alterações em ${saveRow.title || saveRow.title_id}${slotSuffix} (${modeTag})`);
        } else {
          const sz = typeof d.bytes === 'number' ? ` (${safeFmtSize(d.bytes)})` : '';
          notify(`Backup enviado: ${saveRow.title || saveRow.title_id}${slotSuffix}${sz} • ${modeTag}`);
        }
        if (refreshAfter) fetchRemote(true);
        result = { ok: true, fatal: false };
      } else {
        notify(d.error || `Falha no backup LAN de ${saveRow.title_id}`);
        result = { ok: false, fatal: false };
      }
    } catch {
      if (mountedRef.current) notify('Erro de rede ao enviar backup LAN');
      result = { ok: false, fatal: true };
    } finally {
      if (mountedRef.current && !keepBusy) {
        setBackupBusyKey('');
        fetchConfig(true, true);
      }
    }
    return result;
  };

  const handleBackupAllSlots = async (saveRow) => {
    const slots = Array.isArray(saveRow.slots) ? saveRow.slots : [];
    if (slots.length === 0) {
      await handleBackupLan(saveRow);
      return;
    }
    const key = `${saveRow.user}:${saveRow.title_id}`;
    setBackupBusyKey(key);
    let anyOk = false;
    try {
      for (const slot of slots) {
        if (!mountedRef.current) break;
        // eslint-disable-next-line no-await-in-loop
        const res = await handleBackupLan(saveRow, slot, { keepBusy: true, refreshAfter: false });
        if (res.ok) anyOk = true;
        if (res.fatal) break;
      }
    } finally {
      if (mountedRef.current) {
        setBackupBusyKey('');
        if (anyOk) fetchRemote(true);
        fetchConfig(true, true);
      }
    }
  };

  const handleOpenVersions = async (game) => {
    if (restoring) return;
    if (selectedGame?.title_id === game.title_id && !versionsError) {
      setSelectedGame(null);
      setVersionsList([]);
      setSelectedVersion('');
      setRestoreError('');
      setOverwritePrompt(null);
      return;
    }

    const reqId = ++versionsReqRef.current;
    setSelectedGame({ title_id: game.title_id, game_name: game.game_name || game.title_id });
    setVersionsList([]);
    setSelectedVersion('');
    setVersionsError('');
    setRestoreError('');
    setOverwritePrompt(null);
    setVersionsLoading(true);

    try {
      const r = await fetch(
        '/api/autosync/versions?title_id=' + encodeURIComponent(game.title_id),
        { cache: 'no-store' }
      );
      const d = await parseJsonSafe(r);
      if (!mountedRef.current || reqId !== versionsReqRef.current) return;

      if (r.ok && d.ok) {
        const list = Array.isArray(d.data?.versions) ? d.data.versions : [];
        if (d.data?.game_name) {
          setSelectedGame({ title_id: game.title_id, game_name: d.data.game_name });
        }
        setVersionsList(list);
        if (list.length > 0) {
          setSelectedVersion(formatVersionId(list[0]));
          setTargetDirName(list[0].dir_name || '');
        } else {
          setTargetDirName('');
        }
      } else {
        setVersionsError(d.error || 'Erro ao carregar versões remotas');
      }
    } catch {
      if (!mountedRef.current || reqId !== versionsReqRef.current) return;
      setVersionsError('Erro de rede ao carregar versões');
    } finally {
      if (mountedRef.current && reqId === versionsReqRef.current) {
        setVersionsLoading(false);
      }
    }
  };

  const closeRestorePanel = () => {
    if (restoring || deleting) return;
    versionsReqRef.current += 1;
    setSelectedGame(null);
    setVersionsList([]);
    setSelectedVersion('');
    setVersionsError('');
    setRestoreError('');
    setOverwritePrompt(null);
    setDeletePrompt(null);
  };

  const performDeleteRemote = async (prompt) => {
    if (!prompt || deleting || restoring) return;
    setDeleting(true);
    try {
      const r = await fetch('/api/autosync/delete', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: toFormBody({
          title_id: prompt.title_id,
          version: prompt.version || '',
        }),
      });
      const d = await parseJsonSafe(r);
      if (!mountedRef.current) return;
      if (r.ok && d.ok) {
        notify(
          prompt.version
            ? `Versão excluída de ${prompt.game_name || prompt.title_id}`
            : `Todos os backups remotos de ${prompt.game_name || prompt.title_id} foram excluídos`
        );
        setDeletePrompt(null);
        await fetchRemote(true);
        if (!mountedRef.current) return;
        if (!prompt.version && selectedGame?.title_id === prompt.title_id) {
          setSelectedGame(null);
          setVersionsList([]);
          setSelectedVersion('');
          setTargetDirName('');
          setOverwritePrompt(null);
        } else if (prompt.version && selectedGame?.title_id === prompt.title_id) {
          const remaining = versionsList.filter((v) => formatVersionId(v) !== prompt.version);
          setVersionsList(remaining);
          setSelectedVersion(formatVersionId(remaining[0]) || '');
          setTargetDirName(remaining[0]?.dir_name || '');
          if (remaining.length === 0) {
            setSelectedGame(null);
            setOverwritePrompt(null);
          }
        }
      } else {
        notify(d.error || 'Erro ao excluir backup remoto');
      }
    } catch {
      if (mountedRef.current) notify('Erro de rede ao excluir backup remoto');
    } finally {
      if (mountedRef.current) setDeleting(false);
    }
  };

  const performRestore = async (forceFlag, snapshot = null) => {
    const useSnapshot = forceFlag === 1 && snapshot;
    const titleId = useSnapshot ? snapshot.title_id : selectedGame?.title_id;
    const effectiveUser = useSnapshot
      ? snapshot.user
      : (targetUserMode === '__custom__' ? customUser : targetUserMode).trim();
    const version = useSnapshot ? snapshot.version : selectedVersion;
    const dirName = useSnapshot ? String(snapshot.dir_name || '') : targetDirName.trim();
    const resignFlag = useSnapshot ? Boolean(snapshot.auto_resign) : autoResign;
    const aid = useSnapshot ? String(snapshot.resign_aid || '') : resignAid.trim();

    if (!titleId) return;
    if (forceFlag === 1 && !useSnapshot) return;

    if (!version) {
      setRestoreError('Selecione uma versão para restaurar.');
      return;
    }
    if (!effectiveUser) {
      setRestoreError('Informe o usuário local de destino.');
      return;
    }
    if (targetUserMode === '__custom__' && !/^[0-9a-fA-F]{1,16}$/.test(effectiveUser)) {
      setRestoreError('ID de usuário inválido. Use apenas caracteres hexadecimais (1–16).');
      return;
    }
    if (dirName && !/^[a-zA-Z0-9_-]{1,31}$/.test(dirName)) {
      setRestoreError('Nome do slot (dir_name) inválido. Use apenas letras, números, _ ou - (máx. 31).');
      return;
    }
    if (aid && (!/^[0-9a-fA-F]{16}$/.test(aid) || /^0{16}$/.test(aid) || /^[fF]{16}$/.test(aid))) {
      setRestoreError('Account ID inválido. Informe 16 caracteres hexadecimais (não pode ser todo 0 ou todo F).');
      return;
    }

    const reqId = ++restoreReqRef.current;
    setRestoring(true);
    setRestoreError('');
    if (forceFlag === 1) setOverwritePrompt(null);

    try {
      const r = await fetch('/api/autosync/restore', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: toFormBody({
          user: effectiveUser,
          title_id: titleId,
          version,
          dir_name: dirName,
          auto_resign: resignFlag ? '1' : '0',
          resign_aid: aid,
          force: forceFlag ? '1' : '0',
        }),
      });
      const d = await parseJsonSafe(r);
      if (!mountedRef.current || reqId !== restoreReqRef.current) return;

      if (r.status === 409 && d.code === -2) {
        setOverwritePrompt({
          title_id: titleId,
          user: effectiveUser,
          version,
          dir_name: dirName,
          auto_resign: resignFlag,
          resign_aid: aid,
          message: d.error || 'Save local já existe. Deseja sobrescrever com backup de segurança?',
        });
        return;
      }

      if (r.status === 409 && d.code === -3) {
        const msg = d.error || `Jogo ${titleId} em execução! Feche o jogo antes de restaurar.`;
        setRestoreError(msg);
        notify(msg);
        return;
      }

      if (r.ok && d.ok) {
        setOverwritePrompt(null);
        setRestoreError('');
        const tags = [];
        if (d.mode === 'decrypted') tags.push('descriptografado');
        if (d.offline) tags.push('offline');
        else if (d.resigned) tags.push('resigned');
        if (d.db_updated) tags.push('savedata.db');
        const extra = tags.length > 0 ? ` (${tags.join(', ')})` : '';
        notify(`Save ${titleId}${d.dir_name ? ` [${d.dir_name}]` : ''} restaurado para ${effectiveUser}${extra}`);
        if (typeof onRefresh === 'function') onRefresh();
        fetchConfig(true, true);
      } else {
        const msg = d.error || 'Falha ao restaurar save';
        setRestoreError(msg);
        notify(msg);
      }
    } catch {
      if (!mountedRef.current || reqId !== restoreReqRef.current) return;
      const msg = 'Erro de rede ao restaurar save';
      setRestoreError(msg);
      notify(msg);
    } finally {
      if (mountedRef.current && reqId === restoreReqRef.current) {
        setRestoring(false);
      }
    }
  };

  const healthPillClass =
    healthState === 'online' ? 'ok' : healthState === 'offline' ? 'err' : '';
  const healthPillLabel =
    healthState === 'online' ? 'Online' : healthState === 'offline' ? 'Offline' : 'Não testado';
  const healthDotColor =
    healthState === 'online'
      ? 'var(--ok)'
      : healthState === 'offline'
        ? 'var(--err)'
        : 'var(--dim)';

  const effectiveTargetVersion = versionsList.find((v) => formatVersionId(v) === selectedVersion);
  const allLocalSaves = lib?.saves || [];
  const visibleSaves = hideSystemDirs
    ? allLocalSaves.filter((s) => !isSystemSaveDir(s.title_id))
    : allLocalSaves;

  return (
    <>
      {/* Card 1: Configuração PS4 Auto-Sync */}
      <div className="om-card">
        <div className="om-card-head" style={{ marginBottom: configOpen ? 12 : 0 }}>
          <div style={{ display: 'flex', alignItems: 'center', gap: 10, flexWrap: 'wrap' }}>
            <span className="om-card-label">Configuração PS4 Auto-Sync (Servidor LAN)</span>
            <span className={`om-pill ${healthPillClass}`} title={healthDetail || undefined}>
              <span className="om-as-dot" style={{ background: healthDotColor }} />
              {healthPillLabel}
            </span>
            {pfsNative === true && (
              <span className="om-pill ok" title="Montagem PFS nativa ativa via /dev/sbl_srv + libSceFsInternalForVsh.sprx (100% independente do Apollo)">
                PFS Nativo Ativo
              </span>
            )}
            {pfsNative !== true && helperOnline === true && (
              <span className="om-pill ok" title="Helper de saves ativo (backup/restore descriptografado)">
                Save Helper Ativo
              </span>
            )}
            {(pfsNative === false && helperOnline === false) && (
              <span className="om-pill warn" title="Montagem PFS indisponível — backups locais serão feitos em Raw PFS">
                Modo Raw PFS
              </span>
            )}
            {enabled && (
              <span className="om-pill blue">Auto-Sync Ativo</span>
            )}
          </div>
          <button
            type="button"
            className="om-btn"
            onClick={() => setConfigOpen((v) => !v)}
          >
            {configOpen ? 'Ocultar' : 'Configurar'}
          </button>
        </div>

        {configOpen && (
          <form onSubmit={handleSaveConfig}>
            <div className="om-as-grid">
              <label className="om-as-field">
                <span>IP do Servidor</span>
                <input
                  className="om-input mono"
                  type="text"
                  value={serverIp}
                  onChange={(e) => {
                    setServerIp(e.target.value);
                    healthReqRef.current += 1;
                    setHealthTesting(false);
                    setHealthState('untested');
                    setHealthDetail('');
                  }}
                  placeholder="192.168.1.100"
                />
              </label>

              <label className="om-as-field">
                <span>Porta</span>
                <input
                  className="om-input mono"
                  type="number"
                  min="1"
                  max="65535"
                  step="1"
                  value={serverPort}
                  onChange={(e) => {
                    setServerPort(e.target.value);
                    healthReqRef.current += 1;
                    setHealthTesting(false);
                    setHealthState('untested');
                    setHealthDetail('');
                  }}
                  placeholder="8095"
                />
              </label>

              <label className="om-as-field">
                <span>Nome do Console</span>
                <input
                  className="om-input"
                  type="text"
                  value={consoleName}
                  onChange={(e) => setConsoleName(e.target.value)}
                  placeholder="ps4-slim"
                />
              </label>

              <div className="om-as-field">
                <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 6 }}>
                  <label htmlFor="om-as-token-input">Token Bearer</label>
                  {hasToken && !apiToken && (
                    <button
                      type="button"
                      className="om-as-link"
                      onClick={() => setClearToken((v) => !v)}
                    >
                      {clearToken ? 'Manter token' : 'Remover token'}
                    </button>
                  )}
                </div>
                <input
                  id="om-as-token-input"
                  className="om-input mono"
                  type="password"
                  autoComplete="new-password"
                  value={apiToken}
                  onChange={(e) => {
                    setApiToken(e.target.value);
                    if (clearToken) setClearToken(false);
                  }}
                  placeholder={
                    hasToken && !clearToken
                      ? 'Token salvo (deixe vazio para manter)'
                      : clearToken
                        ? 'Token será removido ao salvar'
                        : 'Opcional'
                  }
                />
              </div>

              <label className="om-as-field">
                <span>Intervalo (s)</span>
                <input
                  className="om-input mono"
                  type="number"
                  min="3"
                  max="3600"
                  step="1"
                  value={pollInterval}
                  onChange={(e) => setPollInterval(e.target.value)}
                />
              </label>

              <label className="om-as-field">
                <span>Timeout (s)</span>
                <input
                  className="om-input mono"
                  type="number"
                  min="2"
                  max="120"
                  step="1"
                  value={socketTimeout}
                  onChange={(e) => setSocketTimeout(e.target.value)}
                />
              </label>
            </div>

            <div className="om-as-actions">
              <label className="om-as-check">
                <input
                  type="checkbox"
                  checked={enabled}
                  onChange={(e) => setEnabled(e.target.checked)}
                />
                <span>Habilitar Auto-Sync ao fechar jogo</span>
              </label>

              <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
                <button
                  type="button"
                  className="om-btn"
                  disabled={healthTesting || cfgSaving}
                  onClick={handleTestConnection}
                >
                  {healthTesting ? 'Testando...' : 'Testar Conexão'}
                </button>
                <button
                  type="submit"
                  className="om-btn primary"
                  disabled={cfgSaving || cfgLoading}
                >
                  {cfgSaving ? 'Salvando...' : 'Salvar Configuração'}
                </button>
              </div>
            </div>

            {(meta.last_sync_ts || meta.last_status || meta.last_error || healthDetail) && (
              <div className="om-as-meta">
                {meta.last_sync_ts && (
                  <span>
                    Último sync: <strong className="mono">{fmtDate(meta.last_sync_ts)}</strong>
                  </span>
                )}
                {meta.last_status && (
                  <span>Status: <strong>{meta.last_status}</strong></span>
                )}
                {healthDetail && healthState === 'online' && (
                  <span style={{ color: 'var(--ok)' }}>{healthDetail}</span>
                )}
                {(meta.last_error || (healthDetail && healthState === 'offline')) && (
                  <span style={{ color: 'var(--err)' }}>
                    Último erro: {meta.last_error || healthDetail}
                  </span>
                )}
              </div>
            )}
          </form>
        )}
      </div>

      {/* Card 2: Save Data Local */}
      <div className="om-card">
        <div className="om-card-head">
          <span className="om-card-label">Save Data Local (/user/home/*/savedata)</span>
          <div style={{ display: 'flex', alignItems: 'center', gap: 12, flexWrap: 'wrap' }}>
            <label className="om-as-check">
              <input
                type="checkbox"
                checked={hideSystemDirs}
                onChange={(e) => setHideSystemDirs(e.target.checked)}
              />
              <span>Ocultar pastas de sistema (sce_*)</span>
            </label>
            <button
              type="button"
              className={`om-btn ${status?.auto_backup_saves ? 'primary' : ''}`}
              onClick={onAutoBackupToggle}
            >
              Backup automático ao fechar jogo: {status?.auto_backup_saves ? 'ON' : 'OFF'}
            </button>
          </div>
        </div>

        {visibleSaves.length === 0 ? (
          <div style={{ color: 'var(--muted)' }}>
            {allLocalSaves.length > 0 && hideSystemDirs
              ? 'Apenas pastas de sistema (sce_*) encontradas. Desmarque o filtro acima para exibi-las.'
              : 'Nenhum save encontrado'}
          </div>
        ) : (
          <div className="om-table-wrap">
            <table className="om-table">
              <thead>
                <tr>
                  <th>Usuário</th>
                  <th>Jogo</th>
                  <th>TitleID</th>
                  <th>Ação</th>
                </tr>
              </thead>
              <tbody>
                {visibleSaves.map((s) => {
                  const sysDir = isSystemSaveDir(s.title_id);
                  const rowKey = `${s.user}:${s.title_id}`;
                  const isBusy = backupBusyKey === rowKey;
                  const slots = Array.isArray(s.slots) ? s.slots : [];
                  const activeSlot = selectedSlots[rowKey] || (slots.length > 0 ? slots[0] : '');
                  return (
                    <tr key={rowKey}>
                      <td>
                        <strong>{s.user_name || s.user}</strong>{' '}
                        <span style={{ color: 'var(--muted)' }} className="mono">({s.user})</span>
                      </td>
                      <td>
                        <div>{s.title || s.title_id}</div>
                        {slots.length > 1 && (
                          <div style={{ marginTop: 4, display: 'flex', alignItems: 'center', gap: 6 }}>
                            <span style={{ fontSize: 11.5, color: 'var(--muted)' }}>{slots.length} slots:</span>
                            <select
                              className="om-input mono"
                              style={{ padding: '2px 6px', fontSize: 12, width: 'auto', minWidth: 120 }}
                              value={activeSlot}
                              onChange={(e) =>
                                setSelectedSlots((prev) => ({ ...prev, [rowKey]: e.target.value }))
                              }
                            >
                              {slots.map((slot) => (
                                <option key={slot} value={slot}>{slot}</option>
                              ))}
                            </select>
                          </div>
                        )}
                        {slots.length === 1 && (
                          <div style={{ fontSize: 11.5, color: 'var(--muted)' }} className="mono">
                            Slot: {slots[0]}
                          </div>
                        )}
                      </td>
                      <td>
                        <div style={{ display: 'inline-flex', alignItems: 'center', gap: 6, flexWrap: 'wrap' }}>
                          <span className="om-pill blue mono">{s.title_id}</span>
                          {sysDir && <span className="om-pill">Sistema</span>}
                          {backupResults[rowKey] === 'unchanged' && (
                            <span className="om-pill" title="Último Backup LAN idêntico ao servidor (SHA-256)">Sem alterações</span>
                          )}
                          {backupResults[rowKey] === 'stored_dec' && (
                            <span className="om-pill ok" title="Backup descriptografado enviado ao servidor">Enviado (Dec)</span>
                          )}
                          {backupResults[rowKey] === 'stored' && (
                            <span className="om-pill ok" title="Novo backup enviado ao servidor">Enviado</span>
                          )}
                        </div>
                      </td>
                      <td>
                        <div style={{ display: 'inline-flex', gap: 6, flexWrap: 'wrap', justifyContent: 'flex-end' }}>
                          <button
                            type="button"
                            className="om-btn"
                            disabled={sysDir || isBusy || (backupBusyKey !== '' && !isBusy)}
                            title={
                              sysDir
                                ? 'Diretório de sistema (backup LAN não aplicável)'
                                : 'Enviar save para o servidor PS4 Auto-Sync'
                            }
                            onClick={() => handleBackupLan(s)}
                          >
                            {isBusy ? 'Enviando...' : 'Backup LAN'}
                          </button>
                          {slots.length > 1 && (
                            <button
                              type="button"
                              className="om-btn"
                              disabled={sysDir || isBusy || (backupBusyKey !== '' && !isBusy)}
                              title={`Enviar todos os ${slots.length} slots para o servidor`}
                              onClick={() => handleBackupAllSlots(s)}
                            >
                              Backup Todos
                            </button>
                          )}
                          <button
                            type="button"
                            className="om-btn"
                            onClick={() => {
                              onTabChange('files');
                              onLoadFiles(s.path);
                            }}
                          >
                            Abrir Pasta
                          </button>
                          <a
                            className="om-btn primary"
                            href={'/api/files/zip?path=' + encodeURIComponent(s.path)}
                          >
                            Baixar .zip
                          </a>
                        </div>
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>
        )}
      </div>

      {/* Card 3: Backups Remotos & Restauração */}
      <div className="om-card">
        <div className="om-card-head">
          <span className="om-card-label">Backups Remotos &amp; Restauração</span>
          <button
            type="button"
            className="om-btn"
            disabled={remoteLoading}
            onClick={() => fetchRemote(false)}
          >
            {remoteLoading ? 'Atualizando...' : 'Atualizar Remotos'}
          </button>
        </div>

        {remoteError && (
          <div className="om-as-banner err" role="alert" style={{ marginBottom: 12 }}>
            <span>{remoteError}</span>
          </div>
        )}

        {remoteLoading && !remoteLoaded ? (
          <div style={{ color: 'var(--muted)' }}>Consultando backups remotos...</div>
        ) : remoteSaves.length === 0 ? (
          <div style={{ color: 'var(--muted)' }}>
            {remoteError
              ? 'Configure o servidor Auto-Sync acima e tente novamente.'
              : 'Nenhum backup remoto encontrado.'}
          </div>
        ) : (
          <div className="om-table-wrap">
            <table className="om-table">
              <thead>
                <tr>
                  <th>TitleID</th>
                  <th>Jogo</th>
                  <th>Versões</th>
                  <th>APP_VER</th>
                  <th>Keystone</th>
                  <th>Último Backup</th>
                  <th>Ação</th>
                </tr>
              </thead>
              <tbody>
                {remoteSaves.map((g) => {
                  const latest = g.latest || {};
                  const isSelected = selectedGame?.title_id === g.title_id;
                  return (
                    <tr key={g.title_id}>
                      <td>
                        <span className="om-pill blue mono">{g.title_id}</span>
                      </td>
                      <td>{g.game_name || g.title_id}</td>
                      <td className="mono">{g.version_count ?? 0}</td>
                      <td className="mono">{fmtAppVer(latest.app_ver)}</td>
                      <td><KeystoneBadge item={latest} /></td>
                      <td>
                        <div className="mono" style={{ fontSize: 13 }}>{fmtDate(latest.created_at)}</div>
                        {typeof latest.size_bytes === 'number' && (
                          <div style={{ fontSize: 11.5, color: 'var(--muted)' }} className="mono">
                            {safeFmtSize(latest.size_bytes)}
                          </div>
                        )}
                      </td>
                      <td>
                        <div style={{ display: 'inline-flex', gap: 6, flexWrap: 'wrap' }}>
                          <button
                            type="button"
                            className={`om-btn ${isSelected ? 'primary' : ''}`}
                            disabled={restoring || deleting}
                            onClick={() => handleOpenVersions(g)}
                          >
                            {isSelected ? (versionsError ? 'Tentar Novamente' : 'Fechar Versões') : 'Ver Versões'}
                          </button>
                          <button
                            type="button"
                            className="om-btn danger"
                            disabled={restoring || deleting}
                            title="Excluir todos os backups remotos deste jogo (não afeta o save no PS4)"
                            onClick={() =>
                              setDeletePrompt({
                                title_id: g.title_id,
                                game_name: g.game_name || g.title_id,
                                version: '',
                              })
                            }
                          >
                            Excluir
                          </button>
                        </div>
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>
        )}

        {deletePrompt && (
          <div className="om-as-banner err" role="alertdialog" aria-label="Confirmar exclusão" style={{ marginTop: 12 }}>
            <div style={{ display: 'flex', flexDirection: 'column', gap: 4 }}>
              <strong>
                {deletePrompt.version
                  ? `Excluir esta versão remota de ${deletePrompt.game_name}?`
                  : `Excluir TODOS os backups remotos de ${deletePrompt.game_name}?`}
              </strong>
              <span style={{ fontSize: 12.5, opacity: 0.9 }}>
                ({deletePrompt.title_id}
                {deletePrompt.version ? ` • versão ${deletePrompt.version}` : ''}) — O save local no PS4 não será afetado.
              </span>
            </div>
            <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', flexShrink: 0 }}>
              <button
                type="button"
                className="om-btn"
                disabled={deleting}
                onClick={() => setDeletePrompt(null)}
              >
                Cancelar
              </button>
              <button
                type="button"
                className="om-btn danger"
                disabled={deleting}
                onClick={() => performDeleteRemote(deletePrompt)}
              >
                {deleting ? 'Excluindo...' : 'Confirmar Exclusão'}
              </button>
            </div>
          </div>
        )}

        {selectedGame && (
          <div className="om-as-panel">
            <div className="om-card-head" style={{ marginBottom: 10 }}>
              <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
                <span className="om-card-label">Restaurar Save</span>
                <span className="om-pill blue mono">{selectedGame.title_id}</span>
                <strong style={{ fontSize: 14 }}>{selectedGame.game_name}</strong>
              </div>
              <button type="button" className="om-btn" disabled={restoring} onClick={closeRestorePanel}>
                Fechar
              </button>
            </div>

            {versionsLoading ? (
              <div style={{ color: 'var(--muted)' }}>Carregando versões...</div>
            ) : versionsError ? (
              <div className="om-as-banner err" role="alert">
                <span>{versionsError}</span>
              </div>
            ) : versionsList.length === 0 ? (
              <div style={{ color: 'var(--muted)' }}>Nenhuma versão disponível para este título.</div>
            ) : (
              <>
                <div className="om-as-grid restore">
                  <label className="om-as-field" style={{ gridColumn: '1 / -1' }}>
                    <span>Versão do Backup</span>
                    <select
                      className="om-input mono"
                      value={selectedVersion}
                      onChange={(e) => {
                        const nv = e.target.value;
                        setSelectedVersion(nv);
                        const found = versionsList.find((item) => formatVersionId(item) === nv);
                        setTargetDirName(found?.dir_name || '');
                        setOverwritePrompt(null);
                        setRestoreError('');
                      }}
                    >
                      {versionsList.map((v, idx) => {
                        const vid = formatVersionId(v) || String(idx);
                        return (
                          <option key={vid} value={vid}>
                            {versionLabel(v)}
                          </option>
                        );
                      })}
                    </select>
                  </label>

                  <label className="om-as-field">
                    <span>Usuário Local de Destino</span>
                    <select
                      className="om-input"
                      value={targetUserMode}
                      onChange={(e) => {
                        userSelectionManualRef.current = true;
                        setTargetUserMode(e.target.value);
                        setOverwritePrompt(null);
                        setRestoreError('');
                      }}
                    >
                      {localUsers.map((u) => (
                        <option key={u.user} value={u.user}>
                          {u.user_name} ({u.user})
                        </option>
                      ))}
                      <option value="__custom__">Outro usuário (ID hex)...</option>
                    </select>
                  </label>

                  {targetUserMode === '__custom__' && (
                    <label className="om-as-field">
                      <span>ID Hex do Usuário</span>
                      <input
                        className="om-input mono"
                        type="text"
                        value={customUser}
                        onChange={(e) => {
                          setCustomUser(e.target.value);
                          setOverwritePrompt(null);
                          setRestoreError('');
                        }}
                        placeholder="ex: 10000000"
                      />
                    </label>
                  )}

                  <label className="om-as-field">
                    <span>Slot / dir_name (opcional)</span>
                    <input
                      className="om-input mono"
                      type="text"
                      maxLength={31}
                      value={targetDirName}
                      onChange={(e) => {
                        setTargetDirName(e.target.value);
                        setOverwritePrompt(null);
                        setRestoreError('');
                      }}
                      placeholder="Auto (do backup)"
                    />
                  </label>

                  <label className="om-as-field">
                    <span>Account ID explícito (16 hex, opcional)</span>
                    <input
                      className="om-input mono"
                      type="text"
                      maxLength={16}
                      value={resignAid}
                      onChange={(e) => {
                        setResignAid(e.target.value.replace(/[^0-9a-fA-F]/g, ''));
                        setOverwritePrompt(null);
                        setRestoreError('');
                      }}
                      placeholder="Auto (0123456789ABCDEF)"
                    />
                  </label>
                </div>

                {effectiveTargetVersion && (
                  <div className="om-as-meta" style={{ marginTop: 10 }}>
                    <span>Tamanho: <strong className="mono">{safeFmtSize(effectiveTargetVersion.size_bytes)}</strong></span>
                    <span>APP_VER: <strong className="mono">{fmtAppVer(effectiveTargetVersion.app_ver)}</strong></span>
                    <span>Keystone: <KeystoneBadge item={effectiveTargetVersion} /></span>
                    {effectiveTargetVersion.source_console && (
                      <span>Origem: <strong>{effectiveTargetVersion.source_console}</strong></span>
                    )}
                    {effectiveTargetVersion.dir_name && (
                      <span>Dir: <strong className="mono">{effectiveTargetVersion.dir_name}</strong></span>
                    )}
                  </div>
                )}

                {effectiveTargetVersion && effectiveTargetVersion.decrypted === false && (
                  <div className="om-as-banner warn" role="note" style={{ marginTop: 10 }}>
                    <span>
                      Este backup está em formato <strong>Raw PFS</strong> (criptografado) e só funciona no
                      mesmo usuário/console de origem. Para restaurar em outro usuário ou outro console com{' '}
                      <strong>Auto-Resign</strong>, é necessário um backup descriptografado (save mount ativo).
                    </span>
                  </div>
                )}

                <div className="om-as-actions" style={{ marginTop: 12 }}>
                  <label className="om-as-check">
                    <input
                      type="checkbox"
                      checked={autoResign}
                      onChange={(e) => {
                        setAutoResign(e.target.checked);
                        setOverwritePrompt(null);
                      }}
                    />
                    <span>Auto-Resign</span>
                  </label>

                  <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
                    <button
                      type="button"
                      className="om-btn danger"
                      disabled={restoring || deleting || !selectedVersion}
                      title="Excluir apenas a versão selecionada do servidor"
                      onClick={() =>
                        setDeletePrompt({
                          title_id: selectedGame.title_id,
                          game_name: selectedGame.game_name || selectedGame.title_id,
                          version: selectedVersion,
                        })
                      }
                    >
                      Excluir Versão
                    </button>
                    <button
                      type="button"
                      className="om-btn primary"
                      disabled={restoring || deleting || !selectedVersion}
                      onClick={() => performRestore(0)}
                    >
                      {restoring ? 'Restaurando...' : 'Restaurar Save'}
                    </button>
                  </div>
                </div>

                {restoreError && (
                  <div className="om-as-banner err" role="alert" style={{ marginTop: 12 }}>
                    <span>{restoreError}</span>
                  </div>
                )}

                {overwritePrompt && (
                  <div className="om-as-banner warn" role="alertdialog" aria-label="Confirmar sobrescrita" style={{ marginTop: 12 }}>
                    <div style={{ display: 'flex', flexDirection: 'column', gap: 4 }}>
                      <strong>Save local já existe. Deseja sobrescrever com backup de segurança?</strong>
                      <span style={{ fontSize: 12.5, opacity: 0.9 }}>
                        {overwritePrompt.message &&
                        overwritePrompt.message !== 'Save local já existe. Deseja sobrescrever com backup de segurança?'
                          ? `${overwritePrompt.message} `
                          : ''}
                        ({overwritePrompt.title_id} → usuário{' '}
                        <span className="mono">{overwritePrompt.user}</span>)
                      </span>
                    </div>
                    <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', flexShrink: 0 }}>
                      <button
                        type="button"
                        className="om-btn"
                        disabled={restoring}
                        onClick={() => setOverwritePrompt(null)}
                      >
                        Cancelar
                      </button>
                      <button
                        type="button"
                        className="om-btn danger"
                        disabled={restoring}
                        onClick={() => performRestore(1, overwritePrompt)}
                      >
                        {restoring ? 'Sobrescrevendo...' : 'Confirmar Sobrescrita'}
                      </button>
                    </div>
                  </div>
                )}
              </>
            )}
          </div>
        )}
      </div>
    </>
  );
}

export default SavesTab;
