import React, { useEffect, useRef, useState, Suspense, lazy } from 'react';
import { ICONS, NAV_GROUPS, ALL_ITEMS } from './constants';
import { useToast } from './hooks';
import { joinPath } from './utils/format';
import { QRCodeModal } from './components/ui/QRCodeModal';
import { ConfirmModal } from './components/modals/ConfirmModal';
import { PromptModal } from './components/modals/PromptModal';
import { MkdirModal } from './components/modals/MkdirModal';
import { UploadModal } from './components/modals/UploadModal';
import { PreviewModal } from './components/modals/PreviewModal';
import { PowerDropdown } from './components/modals/PowerDropdown';
import { CommandPalette } from './components/modals/CommandPalette';
import { NotifyModal } from './components/modals/NotifyModal';

// Lazy load tab components for code splitting
const HomeTab = lazy(() => import('./components/tabs/HomeTab'));
const FilesTab = lazy(() => import('./components/tabs/FilesTab'));
const PkgTab = lazy(() => import('./components/tabs/PkgTab'));
const PayloadsTab = lazy(() => import('./components/tabs/PayloadsTab'));
const AutoloaderTab = lazy(() => import('./components/tabs/AutoloaderTab'));
const SavesTab = lazy(() => import('./components/tabs/SavesTab'));
const MediaTab = lazy(() => import('./components/tabs/MediaTab'));
const ProcessesTab = lazy(() => import('./components/tabs/ProcessesTab'));
const LogsTab = lazy(() => import('./components/tabs/LogsTab'));
const SettingsTab = lazy(() => import('./components/tabs/SettingsTab'));

import { IMAGE_PREVIEW_RE, VIDEO_PREVIEW_RE, TEXT_PREVIEW_RE, TEXT_PREVIEW_MAX_BYTES } from './utils/preview';

function LoadingFallback() {
  return <div className="om-card" style={{ textAlign: 'center', padding: 40 }}>Carregando...</div>;
}

async function parseResponseJson(response) {
  try {
    return await response.json();
  } catch {
    return null;
  }
}

async function getJson(url) {
  try {
    const r = await fetch(url, { cache: 'no-store' });
    const data = await parseResponseJson(r);
    if (!r.ok || data?.ok === false) {
      return {
        ok: false,
        status: r.status,
        data,
        error: data?.error || `Erro HTTP ${r.status}`,
      };
    }
    return { ok: true, status: r.status, data: data || {}, error: '' };
  } catch {
    return { ok: false, status: 0, data: null, error: 'Erro de rede ao conectar ao servidor' };
  }
}

async function postJson(url, fields) {
  try {
    const hasBody = fields !== undefined && fields !== null;
    const init = { method: 'POST' };
    if (hasBody) {
      init.headers = { 'Content-Type': 'application/x-www-form-urlencoded' };
      init.body = typeof fields === 'string'
        ? fields
        : new URLSearchParams(
            Object.entries(fields).map(([k, v]) => [k, v ?? ''])
          ).toString();
    }
    const r = await fetch(url, init);
    const data = await parseResponseJson(r);
    if (!r.ok || data?.ok === false) {
      return {
        ok: false,
        status: r.status,
        data,
        error: data?.error || `Erro HTTP ${r.status}`,
      };
    }
    return { ok: true, status: r.status, data: data || {}, error: '' };
  } catch {
    return { ok: false, status: 0, data: null, error: 'Erro de rede ao conectar ao servidor' };
  }
}

export default function App() {
  const [tab, setTab] = useState('home');
  const [lang, setLang] = useState('pt');
  const [theme, setTheme] = useState('dark');
  const [status, setStatus] = useState(null);
  const [lib, setLib] = useState({ apps: [], media: [], saves: [], logs: [] });
  const [online, setOnline] = useState(false);
  const [cmdOpen, setCmdOpen] = useState(false);
  const [powerOpen, setPowerOpen] = useState(false);
  const [notifyOpen, setNotifyOpen] = useState(false);

  const fallbackHostSim = window.location.hostname === '127.0.0.1' || window.location.hostname === 'localhost';
  const isHostSim = typeof status?.host_sim === 'boolean' ? status.host_sim : fallbackHostSim;
  const quickPaths = isHostSim ? ['/data'] : ['/data', '/data/payloads', '/user/av_contents', '/mnt/usb0'];
  const [browsePath, setBrowsePath] = useState('/data');
  const [fileHistory, setFileHistory] = useState(['/data']);
  const [fileHistIdx, setFileHistIdx] = useState(0);
  const fileHistoryRef = useRef(['/data']);
  const fileHistIdxRef = useRef(0);
  const [entries, setEntries] = useState([]);
  const [pkgs, setPkgs] = useState([]);
  const [pcPkgs, setPcPkgs] = useState(null);
  const [plugins, setPlugins] = useState([]);
  const [preview, setPreview] = useState(null);
  const [mkdirOpen, setMkdirOpen] = useState(false);
  const [promptModal, setPromptModal] = useState(null);
  const [promptVal, setPromptVal] = useState('');
  const [confirmModal, setConfirmModal] = useState(null);
  const [qrOpen, setQrOpen] = useState(false);
  const [qrUrl, setQrUrl] = useState('');
  const [postAction, setPostAction] = useState('none');
  const [autoInstallUpload, setAutoInstallUpload] = useState(() => {
    try {
      return localStorage.getItem('om_pkg_auto_install') !== '0';
    } catch {
      return true;
    }
  });
  const [fanRules, setFanRules] = useState([]);
  const [cleanupItems, setCleanupItems] = useState([]);
  const [klogText, setKlogText] = useState('');
  const [autoloadSeq, setAutoloadSeq] = useState([]);
  const [manualTemp, setManualTemp] = useState(79);
  const [alertTemp, setAlertTemp] = useState(80);
  const [uploadState, setUploadState] = useState(null);
  const [appSearch, setAppSearch] = useState('');
  const [ramHist, setRamHist] = useState([]);
  const [fanHist, setFanHist] = useState([]);
  const [diskHist, setDiskHist] = useState([]);

  const fanSyncedRef = useRef(false);
  const postSyncedRef = useRef(false);
  const autoloadSyncedRef = useRef(false);
  const tabRef = useRef(tab);
  const xhrRef = useRef(null);
  const topRightRef = useRef(null);
  const statusInFlightRef = useRef(false);
  const tabInFlightRef = useRef(false);

  const { toast, showToast } = useToast();

  useEffect(() => {
    tabRef.current = tab;
  }, [tab]);

  useEffect(() => {
    if (theme === 'dark') {
      document.documentElement.setAttribute('data-pmgr-theme', 'dark');
    } else {
      document.documentElement.removeAttribute('data-pmgr-theme');
    }
  }, [theme]);

  useEffect(() => {
    if (!powerOpen && !notifyOpen) return;
    const onMouseDown = (e) => {
      if (topRightRef.current && !topRightRef.current.contains(e.target)) {
        setPowerOpen(false);
        setNotifyOpen(false);
      }
    };
    document.addEventListener('mousedown', onMouseDown);
    return () => document.removeEventListener('mousedown', onMouseDown);
  }, [powerOpen, notifyOpen]);

  const fetchStatus = async () => {
    if (statusInFlightRef.current) return;
    statusInFlightRef.current = true;
    try {
      const res = await getJson('/api/status');
      if (!res.ok) {
        setOnline(false);
        return;
      }
      const d = res.data;
      setStatus(d);
      setOnline(true);
      if (d.fan && !fanSyncedRef.current) {
        fanSyncedRef.current = true;
        setManualTemp(d.fan.target_temp);
        setAlertTemp(d.fan.alert_temp);
      }
      if (d.pkg_job?.post && !postSyncedRef.current) {
        postSyncedRef.current = true;
        setPostAction(d.pkg_job.post);
      }
      if (Array.isArray(d.autoload) && !autoloadSyncedRef.current) {
        autoloadSyncedRef.current = true;
        setAutoloadSeq(d.autoload);
      }
      if (d.memory) {
        setRamHist((prev) => [...prev.slice(-5), Math.round(d.memory.used_pct || 0)]);
      }
      if (d.fan?.target_temp) {
        setFanHist((prev) => [...prev.slice(-5), d.fan.target_temp]);
      }
      const md = (d.disks || []).find((x) => x.mount === '/user') || (d.disks || [])[0];
      if (md) {
        setDiskHist((prev) => [...prev.slice(-5), Math.round(md.used_pct || 0)]);
      }
    } finally {
      statusInFlightRef.current = false;
    }
  };

  const fetchCoreLibrary = async () => {
    const res = await getJson('/api/library');
    if (res.ok) setLib(res.data);
  };

  const fetchPkgs = async () => {
    const res = await getJson('/api/pkg/list');
    if (res.ok) setPkgs(res.data.pkgs || []);
  };

  const fetchPcPkgs = async () => {
    const res = await getJson('/api/pkg/pc/list');
    setPcPkgs(res.data || { ok: false, error: res.error || 'Falha ao consultar o PC' });
  };

  const fetchFanRules = async () => {
    const res = await getJson('/api/fan/rules');
    if (res.ok) setFanRules(res.data.rules || []);
  };

  const fetchCleanup = async () => {
    const res = await getJson('/api/cleanup/scan');
    if (res.ok) setCleanupItems(res.data.items || []);
  };

  const fetchPlugins = async () => {
    const res = await getJson('/api/plugins');
    if (res.ok) setPlugins(res.data.plugins || []);
  };

  const fetchTabData = async (activeTab) => {
    const t = activeTab || tabRef.current;
    if (t === 'home' || t === 'saves' || t === 'media' || t === 'logs') {
      await fetchCoreLibrary();
    } else if (t === 'pkg') {
      await Promise.all([fetchPkgs(), fetchPcPkgs(), fetchCoreLibrary()]);
    } else if (t === 'payloads') {
      await fetchPlugins();
    } else if (t === 'settings') {
      await Promise.all([fetchFanRules(), fetchCleanup()]);
    }
  };

  const fetchLibrary = async () => {
    await fetchTabData(tabRef.current);
  };

  const loadFiles = async (p, opts = {}) => {
    const { push = true } = opts;
    const target = p ?? browsePath;
    const res = await getJson('/api/files?path=' + encodeURIComponent(target));
    if (!res.ok) {
      showToast(res.error || 'Erro ao abrir pasta');
      return false;
    }
    const resolved = res.data.path || target;
    setBrowsePath(resolved);
    setEntries(res.data.entries || []);
    if (push) {
      const curHist = fileHistoryRef.current;
      const curIdx = fileHistIdxRef.current;
      if (curHist[curIdx] !== resolved) {
        const nextHist = curHist.slice(0, curIdx + 1);
        nextHist.push(resolved);
        fileHistoryRef.current = nextHist;
        fileHistIdxRef.current = nextHist.length - 1;
        setFileHistory(nextHist);
        setFileHistIdx(nextHist.length - 1);
      }
    }
    return true;
  };

  const handleFilesBack = async () => {
    if (fileHistIdxRef.current <= 0) return;
    const nextIdx = fileHistIdxRef.current - 1;
    const target = fileHistoryRef.current[nextIdx];
    const ok = await loadFiles(target, { push: false });
    if (ok) {
      fileHistIdxRef.current = nextIdx;
      setFileHistIdx(nextIdx);
    }
  };

  const handleFilesForward = async () => {
    if (fileHistIdxRef.current >= fileHistoryRef.current.length - 1) return;
    const nextIdx = fileHistIdxRef.current + 1;
    const target = fileHistoryRef.current[nextIdx];
    const ok = await loadFiles(target, { push: false });
    if (ok) {
      fileHistIdxRef.current = nextIdx;
      setFileHistIdx(nextIdx);
    }
  };

  useEffect(() => {
    fetchTabData(tab);
    if (tab === 'files' && entries.length === 0) {
      loadFiles();
    }
  }, [tab]);

  const prevPkgStatesRef = useRef({ pull: 'idle', job: 'idle' });
  useEffect(() => {
    const pullState = status?.pkg_job?.pc_pull?.state || 'idle';
    const jobState = status?.pkg_job?.state || 'idle';
    const prev = prevPkgStatesRef.current;
    const pullDone = prev.pull === 'downloading' && pullState !== 'downloading';
    const jobDone = prev.job === 'installing' && jobState !== 'installing';
    prevPkgStatesRef.current = { pull: pullState, job: jobState };
    if ((pullDone || jobDone) && tabRef.current === 'pkg') {
      fetchPkgs();
      if (jobDone) fetchCoreLibrary();
    }
  }, [status?.pkg_job?.pc_pull?.state, status?.pkg_job?.state]);

  useEffect(() => {
    fetchStatus();
    fetchCoreLibrary();

    const pollStatus = () => {
      if (document.hidden) return;
      fetchStatus();
    };
    const pollTab = () => {
      if (document.hidden || tabInFlightRef.current) return;
      tabInFlightRef.current = true;
      Promise.resolve(fetchTabData(tabRef.current)).finally(() => {
        tabInFlightRef.current = false;
      });
    };

    const t1 = setInterval(pollStatus, 2000);
    const t2 = setInterval(pollTab, 15000);

    const onVisibility = () => {
      if (!document.hidden) {
        pollStatus();
        pollTab();
      }
    };
    const onKey = (e) => {
      if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'k') {
        e.preventDefault();
        setCmdOpen((v) => !v);
      } else if (e.key === 'Escape') {
        setPowerOpen(false);
        setNotifyOpen(false);
        setCmdOpen(false);
        setPreview(null);
        setMkdirOpen(false);
        setConfirmModal(null);
        setPromptModal(null);
        setQrOpen(false);
      }
    };

    document.addEventListener('visibilitychange', onVisibility);
    window.addEventListener('keydown', onKey);
    return () => {
      clearInterval(t1);
      clearInterval(t2);
      document.removeEventListener('visibilitychange', onVisibility);
      window.removeEventListener('keydown', onKey);
      if (xhrRef.current) {
        xhrRef.current.abort();
        xhrRef.current = null;
      }
    };
  }, []);

  const openPreview = async (full, name = '', sizeBytes = 0) => {
    if (!full) return;
    const lower = name.toLowerCase();
    const url = `/api/files/download?path=${encodeURIComponent(full)}&inline=1`;
    if (IMAGE_PREVIEW_RE.test(lower)) {
      setPreview({ type: 'image', name, url });
    } else if (VIDEO_PREVIEW_RE.test(lower)) {
      setPreview({ type: 'video', name, url });
    } else if (TEXT_PREVIEW_RE.test(lower)) {
      if (sizeBytes > TEXT_PREVIEW_MAX_BYTES) {
        showToast('Arquivo grande (> 512 KB): iniciando download');
        window.location.href = `/api/files/download?path=${encodeURIComponent(full)}`;
        return;
      }
      try {
        const r = await fetch(url, { cache: 'no-store' });
        if (!r.ok) {
          showToast(`Erro ao carregar preview (HTTP ${r.status})`);
          return;
        }
        const text = await r.text();
        setPreview({ type: 'text', name, path: full, text });
      } catch {
        showToast('Erro de rede ao abrir preview');
      }
    } else {
      window.location.href = `/api/files/download?path=${encodeURIComponent(full)}`;
    }
  };

  const openQrModal = () => {
    const url = status ? `http://${status.ip}:${status.port}` : window.location.origin;
    setQrUrl(url);
    setQrOpen(true);
  };

  const startUploadXhr = (file, destPath, onComplete) => {
    if (xhrRef.current) {
      showToast('Já existe um upload em andamento');
      return;
    }
    const xhr = new XMLHttpRequest();
    xhrRef.current = xhr;
    const startedAt = Date.now();
    setUploadState({ name: file.name, pct: 0, loaded: 0, total: file.size, speedMbps: 0 });

    xhr.upload.onprogress = (ev) => {
      if (!ev.lengthComputable) return;
      const elapsed = Math.max(0.1, (Date.now() - startedAt) / 1000);
      const speedMbps = (ev.loaded / (1024 * 1024)) / elapsed;
      const pct = Math.min(100, Math.round((ev.loaded / ev.total) * 100));
      setUploadState({ name: file.name, pct, loaded: ev.loaded, total: ev.total, speedMbps });
    };

    const finish = (ok, errMsg) => {
      xhrRef.current = null;
      setUploadState(null);
      if (ok) onComplete();
      else if (errMsg) showToast(errMsg);
    };

    xhr.onload = () => {
      try {
        const d = JSON.parse(xhr.responseText || '{}');
        if (xhr.status >= 200 && xhr.status < 300 && d.ok) finish(true);
        else finish(false, d.error || `Erro HTTP ${xhr.status}`);
      } catch {
        finish(false, `Erro HTTP ${xhr.status}`);
      }
    };
    xhr.onerror = () => finish(false, 'Falha de rede no upload');
    xhr.onabort = () => finish(false, 'Upload cancelado');

    xhr.open('POST', `/api/files/upload?path=${encodeURIComponent(destPath)}`);
    xhr.send(file);
  };

  const cancelUpload = () => {
    if (xhrRef.current) xhrRef.current.abort();
  };

  const uploadFile = (e) => {
    const f = e.target.files?.[0];
    e.target.value = '';
    if (!f) return;
    startUploadXhr(f, joinPath(browsePath, f.name), () => {
      showToast('Upload concluído!');
      loadFiles();
    });
  };

  const setFan = async (params) => {
    const res = await postJson('/api/fan', params);
    if (!res.ok) {
      showToast(res.error || 'Erro ao aplicar perfil térmico');
      return false;
    }
    showToast('Perfil térmico atualizado');
    fetchStatus();
    return true;
  };

  const powerAction = async (act, ask) => {
    setPowerOpen(false);
    const run = async () => {
      if (act === 'reboot' || act === 'exit') {
        const controller = new AbortController();
        const timer = setTimeout(() => controller.abort(), 5000);
        try {
          const r = await fetch('/api/power', {
            method: 'POST',
            headers: { 'Content-Type': 'application/x-www-form-urlencoded;charset=UTF-8' },
            body: new URLSearchParams({ action: act }).toString(),
            signal: controller.signal,
          });
          clearTimeout(timer);
          if (!r.ok) {
            const data = await parseResponseJson(r);
            showToast(data?.error || `Erro ao executar comando ${act}`);
            return false;
          }
        } catch {
          clearTimeout(timer);
          // Expected if the console drops the connection while shutting down/rebooting.
        }
        setOnline(false);
        showToast(
          act === 'reboot'
            ? 'Reinício limpo enviado! Após ligar, reative o GoldHEN.'
            : 'Orbis Manager encerrado.'
        );
        return true;
      }
      const res = await postJson('/api/power', { action: act });
      if (!res.ok) {
        showToast(res.error || `Erro ao executar comando ${act}`);
        return false;
      }
      showToast(`Comando ${act} enviado`);
      return true;
    };
    if (ask) {
      setConfirmModal({
        title: act === 'reboot' ? 'Reiniciar PS4 Slim' : 'Encerrar Orbis Manager',
        msg: act === 'reboot' ? 'Deseja reiniciar o console agora?' : 'Deseja encerrar o servidor Orbis Manager?',
        onConfirm: run,
      });
      return;
    }
    await run();
  };

  const runPayload = async (name) => {
    const res = await postJson('/api/payload/run', { name });
    if (!res.ok) {
      showToast(res.error || 'Erro ao executar payload');
      return false;
    }
    showToast(`Payload iniciado: ${name}`);
    return true;
  };

  const saveAutoload = async (seq) => {
    const res = await postJson('/api/autoload/save', { list: seq.join(',') });
    if (!res.ok) {
      showToast(res.error || 'Erro ao salvar autoloader');
      return false;
    }
    setAutoloadSeq(seq);
    showToast('Autoloader salvo');
    return true;
  };

  const installPkg = async (pkgPath) => {
    const res = await postJson('/api/pkg/install', { path: pkgPath, post: postAction });
    if (!res.ok) {
      showToast(res.error || 'Erro ao iniciar instalação');
      return false;
    }
    showToast('PKG adicionado à fila!');
    fetchStatus();
    return true;
  };

  const installPcPkg = async (name, autoInstall = true) => {
    const res = await postJson('/api/pkg/pc/install', {
      name,
      post: postAction,
      install: autoInstall ? 1 : 0,
    });
    if (!res.ok) {
      showToast(res.error || 'Erro ao enviar do PC');
      return false;
    }
    showToast(autoInstall ? 'Adicionado à fila de cópia e instalação!' : 'Adicionado à fila de cópia (/data/pkg)!');
    fetchStatus();
    return true;
  };

  const handleDeletePkg = (pkgPath, pkgName) => {
    setConfirmModal({
      title: 'Excluir PKG do PS4',
      msg: `Apagar permanentemente ${pkgName || pkgPath}?`,
      onConfirm: async () => {
        const res = await postJson('/api/files/delete', { path: pkgPath });
        if (!res.ok) {
          showToast(res.error || 'Erro ao excluir PKG');
          return false;
        }
        showToast('PKG removido do PS4');
        fetchPkgs();
        return true;
      },
    });
  };

  const launchApp = async (titleId) => {
    const res = await postJson('/api/app/launch', { title_id: titleId });
    if (!res.ok) {
      const code = res.data?.code ? ` (${res.data.code})` : '';
      showToast(res.data?.error || `Erro ao abrir${code || ': ' + res.error}`);
      return false;
    }
    showToast(`Abrindo ${titleId}...`);
    return true;
  };

  const killApp = async (titleId) => {
    const res = await postJson('/api/app/kill', { title_id: titleId });
    if (!res.ok) {
      const code = res.data?.code ? ` (${res.data.code})` : '';
      showToast(res.data?.error || `Erro ao fechar${code || ': ' + res.error}`);
      return false;
    }
    showToast(`Fechado: ${titleId}`);
    return true;
  };

  const uninstallApp = (titleId, titleName) => {
    setConfirmModal({
      title: 'Desinstalar Aplicativo',
      msg: `Desinstalar ${titleName} (${titleId})?`,
      onConfirm: async () => {
        const res = await postJson('/api/app/uninstall', { title_id: titleId });
        if (!res.ok) {
          const code = res.data?.code ? ` (${res.data.code})` : '';
          showToast(res.data?.error || `Erro ao desinstalar${code || ': ' + res.error}`);
          return false;
        }
        showToast(`Desinstalado: ${titleId}`);
        fetchCoreLibrary();
        return true;
      },
    });
  };

  const uploadAndInstallPkg = (e) => {
    const f = e.target.files?.[0];
    e.target.value = '';
    if (!f) return;
    const dest = isHostSim ? `./${f.name}` : `/data/pkg/${f.name}`;
    startUploadXhr(f, dest, async () => {
      if (autoInstallUpload) {
        showToast('PKG enviado para /data/pkg! Enfileirando instalação...');
        await installPkg(dest);
      } else {
        showToast('PKG enviado e salvo em /data/pkg!');
      }
      fetchPkgs();
    });
  };

  const ejectUsb = async (mp) => {
    const res = await postJson('/api/usb/eject', { mount: mp });
    if (!res.ok) {
      showToast(res.error || 'Erro ao ejetar USB');
      return false;
    }
    showToast(`${mp} pronto para remover!`);
    fetchStatus();
    return true;
  };

  const fetchKlog = async () => {
    const res = await getJson('/api/klog');
    if (!res.ok) {
      showToast(res.error || 'Erro ao ler klog');
      return;
    }
    setKlogText(res.data.klog || '');
  };

  const currentTab = ALL_ITEMS.find((i) => i.id === tab);
  const hist = status?.temp_history || [];
  const minT = hist.length ? Math.min(...hist) : '--';
  const maxT = hist.length ? Math.max(...hist) : '--';
  const mainDisk = (status?.disks || []).find((d) => d.mount === '/user') || (status?.disks || [])[0];
  const diskPct = mainDisk ? Math.min(100, Math.round(mainDisk.used_pct)) : 0;
  const filteredApps = lib.apps.filter((a) => (a.title + a.title_id).toLowerCase().includes(appSearch.toLowerCase()));

  const handleCopyClick = (full) => {
    setPromptVal(full + '.bak');
    setPromptModal({
      title: 'Copiar Arquivo',
      label: `Origem: ${full}`,
      btnLabel: 'Copiar',
      onSubmit: async (dest) => {
        const res = await postJson('/api/files/copy', { from: full, to: dest });
        if (!res.ok) {
          showToast(res.error || 'Erro ao copiar');
          return false;
        }
        showToast('Arquivo copiado!');
        loadFiles();
        return true;
      },
    });
  };

  const handleRenameClick = (full) => {
    setPromptVal(full);
    setPromptModal({
      title: 'Renomear / Mover',
      label: `Atual: ${full}`,
      btnLabel: 'Salvar',
      onSubmit: async (dest) => {
        const res = await postJson('/api/files/rename', { from: full, to: dest });
        if (!res.ok) {
          showToast(res.error || 'Erro ao renomear');
          return false;
        }
        showToast('Renomeado!');
        loadFiles();
        return true;
      },
    });
  };

  const handleDeleteClick = (full) => {
    setConfirmModal({
      title: 'Apagar Arquivo / Pasta',
      msg: `Tem certeza que deseja apagar ${full}?`,
      onConfirm: async () => {
        const res = await postJson('/api/files/delete', { path: full });
        if (!res.ok) {
          showToast(res.error || 'Erro ao remover');
          return false;
        }
        showToast('Removido');
        loadFiles();
        return true;
      },
    });
  };

  const handleSavePreview = async (path, content) => {
    try {
      const r = await fetch('/api/files/save?path=' + encodeURIComponent(path), { method: 'POST', body: content });
      const d = await parseResponseJson(r);
      if (!r.ok || d?.ok === false) {
        showToast(d?.error || `Erro ao salvar (HTTP ${r.status})`);
        return false;
      }
      showToast('Arquivo salvo!');
      loadFiles();
      return true;
    } catch {
      showToast('Erro de rede ao salvar arquivo');
      return false;
    }
  };

  const handleClearQueue = async () => {
    const res = await postJson('/api/pkg/queue/clear');
    if (!res.ok) {
      showToast(res.error || 'Erro ao limpar fila');
      return false;
    }
    showToast('Fila de instalação limpa');
    fetchStatus();
    return true;
  };

  const handleClearPcQueue = async () => {
    const res = await postJson('/api/pkg/pc/queue/clear');
    if (!res.ok) {
      showToast(res.error || 'Erro ao limpar fila do PC');
      return false;
    }
    showToast('Fila de cópia do PC limpa');
    fetchStatus();
    return true;
  };

  const handleTogglePlugin = async (name, enabled) => {
    const res = await postJson('/api/plugins/toggle', { name, enabled });
    if (!res.ok) {
      showToast(res.error || 'Erro ao alterar plugin');
      return false;
    }
    showToast(`${name} ${enabled ? 'ativado' : 'desativado'}`);
    fetchPlugins();
    return true;
  };

  const handleRunAutoloader = async () => {
    const res = await postJson('/api/autoload/run');
    if (!res.ok) {
      showToast(res.error || 'Erro ao executar autoloader');
      return false;
    }
    showToast(`Autoloader executou ${res.data?.ran || 0} payload(s)`);
    return true;
  };

  const handleAutoBackupToggle = async () => {
    const next = status?.auto_backup_saves ? 0 : 1;
    const res = await postJson('/api/saves/autobackup', { enabled: next });
    if (!res.ok) {
      showToast(res.error || 'Erro ao alterar backup automático');
      return false;
    }
    showToast(next ? 'Backup automático ao fechar jogo: ON' : 'Backup automático: OFF');
    fetchStatus();
    return true;
  };

  const handleSaveFanRule = async (tid, mode) => {
    const res = await postJson('/api/fan/rules', { title_id: tid, mode });
    if (!res.ok) {
      showToast(res.error || 'Erro ao salvar regra');
      return false;
    }
    showToast('Regra salva');
    fetchFanRules();
    return true;
  };

  const handleDeleteFanRule = async (tid) => {
    const res = await postJson('/api/fan/rules', { title_id: tid, mode: 'delete' });
    if (!res.ok) {
      showToast(res.error || 'Erro ao remover regra');
      return false;
    }
    showToast('Regra removida');
    fetchFanRules();
    return true;
  };

  const handleScanCleanup = async () => {
    const res = await getJson('/api/cleanup/scan');
    if (!res.ok) {
      showToast(res.error || 'Erro ao escanear arquivos');
      return;
    }
    setCleanupItems(res.data.items || []);
  };

  const handleDeleteCleanupItem = (path) => {
    setConfirmModal({
      title: 'Limpar Arquivo',
      msg: `Apagar ${path}?`,
      onConfirm: async () => {
        const res = await postJson('/api/files/delete', { path });
        if (!res.ok) {
          showToast(res.error || 'Erro ao remover arquivo');
          return false;
        }
        showToast('Removido');
        fetchCleanup();
        return true;
      },
    });
  };

  const handlePostActionChange = async (action) => {
    const res = await postJson('/api/pkg/post', { action });
    if (!res.ok) {
      showToast(res.error || 'Erro ao atualizar ação pós-instalação');
      return false;
    }
    setPostAction(action);
    return true;
  };

  const handleAutoInstallToggle = () => {
    const next = !autoInstallUpload;
    setAutoInstallUpload(next);
    try {
      localStorage.setItem('om_pkg_auto_install', next ? '1' : '0');
    } catch {
      /* ignore storage errors */
    }
    showToast(next ? 'Auto-instalar ao enviar: ON' : 'Auto-instalar ao enviar: OFF (apenas envia para /data/pkg)');
  };

  const handleAutoDeleteToggle = async () => {
    const next = status?.pkg_job?.auto_delete ? 0 : 1;
    const res = await postJson('/api/pkg/autodelete', { enabled: next });
    if (!res.ok) {
      showToast(res.error || 'Erro ao alterar auto-apagar .pkg');
      return false;
    }
    showToast(next ? 'Auto-apagar .pkg ativado (/data)' : 'Auto-apagar .pkg desativado');
    fetchStatus();
    return true;
  };

  const handleSendNotify = async (msg) => {
    const res = await postJson('/api/notify', { msg });
    if (!res.ok) {
      showToast(res.error || 'Erro ao enviar notificação');
      return false;
    }
    showToast('Notificação enviada para a TV');
    return true;
  };

  return (
    <div className="om-shell">
      <aside className="om-sidebar">
        <div className="om-console-card">
          <div className="om-avatar">OM</div>
          <div>
            <div style={{ fontSize: 11, color: 'var(--muted)' }}>PlayStation 4 Slim</div>
            <div style={{ fontWeight: 700, fontSize: 13.5 }}>Orbis Manager</div>
          </div>
        </div>

        {NAV_GROUPS.map((g) => (
          <div key={g.en}>
            <div className="om-nav-section">{lang === 'pt' ? g.pt : g.en}</div>
            {g.items.map((item) => (
              <button
                key={item.id}
                type="button"
                className={`om-nav-item ${tab === item.id ? 'active' : ''}`}
                aria-current={tab === item.id ? 'page' : undefined}
                onClick={() => setTab(item.id)}
              >
                <span className="om-nav-left">
                  {ICONS[item.id]}
                  <span>{lang === 'pt' ? item.pt : item.en}</span>
                </span>
                {item.id === 'pkg' && (status?.pkg_job?.queue?.length > 0) && (
                  <span className="om-nav-badge">{status.pkg_job.queue.length}</span>
                )}
              </button>
            ))}
          </div>
        ))}

        <div className="om-qr-box">
          <div style={{ fontWeight: 700, fontSize: 12.5, marginBottom: 4 }}>Abrir no celular</div>
          <div style={{ fontSize: 11.5, color: 'var(--muted)', lineHeight: 1.4 }}>
            Acesse <span className="mono">{status ? `${status.ip}:${status.port}` : '7070'}</span> em qualquer aparelho na rede.
          </div>
          <button type="button" className="om-qr-btn" onClick={openQrModal}>Mostrar QR Code</button>
        </div>

        <div className="om-status-foot">
          <div className="om-ps4-circle">PS4</div>
          <div>
            <div style={{ fontWeight: 600, fontSize: 12.5 }}>{online ? 'Server online' : 'Server offline'}</div>
            <div style={{ fontSize: 11, color: 'var(--muted)' }}>
              <span style={{ color: online ? 'var(--ok)' : 'var(--err)' }}>●</span> OrbisOS • {status?.temp_c ?? '--'}°C
            </div>
          </div>
        </div>
      </aside>

      <div className="om-main">
        <header className="om-topbar">
          <div className="om-breadcrumb">
            <span>Dashboard</span>
            <span>&gt;</span>
            <strong>{lang === 'pt' ? currentTab?.pt : currentTab?.en}</strong>
          </div>

          <div className="om-top-right" ref={topRightRef}>
            <button type="button" className="om-btn" onClick={() => setTheme(theme === 'dark' ? 'light' : 'dark')} title="Tema Claro/Escuro">
              {theme === 'dark' ? '☀️ Claro' : '🌙 Escuro'}
            </button>
            <input
              className="om-search"
              placeholder="Buscar jogos..."
              aria-label="Buscar jogos"
              value={appSearch}
              onChange={(e) => setAppSearch(e.target.value)}
              onFocus={() => { if (tab !== 'home') setTab('home'); }}
            />
            <button type="button" className="om-btn om-btn-cmd" onClick={() => setCmdOpen(true)}>Ctrl+K</button>
            <button
              type="button"
              className="om-icon-btn"
              onClick={() => setLang(lang === 'pt' ? 'en' : 'pt')}
              title="Idioma"
              aria-label={`Alternar idioma (atual: ${lang.toUpperCase()})`}
            >
              <span style={{ fontSize: 11, fontWeight: 700 }}>{lang.toUpperCase()}</span>
            </button>
            <NotifyModal isOpen={notifyOpen} onClose={() => setNotifyOpen(false)} onSend={handleSendNotify} />
            <PowerDropdown
              isOpen={powerOpen}
              onClose={() => setPowerOpen(false)}
              onReboot={() => powerAction('reboot', true)}
              onExit={() => powerAction('exit', true)}
              onBuzzer={() => powerAction('buzzer', false)}
            />
            <button
              type="button"
              className="om-icon-btn"
              onClick={() => { setNotifyOpen((v) => !v); setPowerOpen(false); }}
              title="Notificações TV"
              aria-label="Notificações na TV"
              aria-expanded={notifyOpen}
            >
              🔔
            </button>
            <button
              type="button"
              className="om-icon-btn"
              onClick={() => { setPowerOpen((v) => !v); setNotifyOpen(false); }}
              title="Energia"
              aria-label="Menu de energia"
              aria-expanded={powerOpen}
            >
              ⏻
            </button>
          </div>
        </header>

        <div className="om-scroll">
          <div className="om-container">
            <Suspense fallback={<LoadingFallback />}>
              {uploadState && (
                <UploadModal
                  isOpen={true}
                  fileName={uploadState.name}
                  progress={uploadState.pct}
                  speed={uploadState.speedMbps}
                  onCancel={cancelUpload}
                />
              )}

              {tab === 'home' && (
                <HomeTab
                  status={status}
                  lib={lib}
                  ramHist={ramHist}
                  fanHist={fanHist}
                  diskHist={diskHist}
                  mainDisk={mainDisk}
                  diskPct={diskPct}
                  hist={hist}
                  minT={minT}
                  maxT={maxT}
                  filteredApps={filteredApps}
                  onTabChange={setTab}
                  onLaunchApp={launchApp}
                  onKillApp={killApp}
                  onUninstallApp={uninstallApp}
                  onEjectUsb={ejectUsb}
                />
              )}

              {tab === 'files' && (
                <FilesTab
                  quickPaths={quickPaths}
                  browsePath={browsePath}
                  entries={entries}
                  canGoBack={fileHistIdx > 0}
                  canGoForward={fileHistIdx < fileHistory.length - 1}
                  onBackClick={handleFilesBack}
                  onForwardClick={handleFilesForward}
                  onRefreshClick={() => loadFiles(browsePath, { push: false })}
                  onQuickPathClick={(p) => loadFiles(p)}
                  onPathChange={(e) => setBrowsePath(e.target.value)}
                  onGoClick={(p) => loadFiles(p ?? browsePath)}
                  onUpClick={() => {
                    if (browsePath === '/' || browsePath === '.') return;
                    const normalized = browsePath.replace(/\/+$/, '');
                    const idx = normalized.lastIndexOf('/');
                    loadFiles(idx > 0 ? normalized.slice(0, idx) : '/');
                  }}
                  onMkdirClick={() => setMkdirOpen(true)}
                  onUploadChange={uploadFile}
                  onOpenPreview={openPreview}
                  onCopyClick={handleCopyClick}
                  onRenameClick={handleRenameClick}
                  onDeleteClick={handleDeleteClick}
                />
              )}

              {tab === 'pkg' && (
                <PkgTab
                  pkgs={pkgs}
                  pcPkgs={pcPkgs}
                  installedApps={lib?.apps || []}
                  onInstallPcPkg={installPcPkg}
                  onDeletePkg={handleDeletePkg}
                  status={status}
                  postAction={postAction}
                  onRefresh={fetchLibrary}
                  onUploadAndInstall={uploadAndInstallPkg}
                  onPostActionChange={handlePostActionChange}
                  autoInstallUpload={autoInstallUpload}
                  onAutoInstallToggle={handleAutoInstallToggle}
                  onAutoDeleteToggle={handleAutoDeleteToggle}
                  onInstallPkg={installPkg}
                  onClearQueue={handleClearQueue}
                  onClearPcQueue={handleClearPcQueue}
                />
              )}

              {tab === 'payloads' && (
                <PayloadsTab
                  status={status}
                  plugins={plugins}
                  onRefresh={fetchLibrary}
                  onRunPayload={runPayload}
                  onTogglePlugin={handleTogglePlugin}
                />
              )}

              {tab === 'autoloader' && (
                <AutoloaderTab
                  status={status}
                  autoloadSeq={autoloadSeq}
                  onRunAutoloader={handleRunAutoloader}
                  onSaveAutoload={saveAutoload}
                />
              )}

              {tab === 'saves' && (
                <SavesTab
                  lib={lib}
                  status={status}
                  onTabChange={setTab}
                  onLoadFiles={loadFiles}
                  onAutoBackupToggle={handleAutoBackupToggle}
                  showToast={showToast}
                  onRefresh={fetchCoreLibrary}
                />
              )}

              {tab === 'media' && (
                <MediaTab
                  lib={lib}
                  onOpenPreview={openPreview}
                />
              )}

              {tab === 'processes' && (
                <ProcessesTab status={status} />
              )}

              {tab === 'logs' && (
                <LogsTab
                  lib={lib}
                  klogText={klogText}
                  onFetchKlog={fetchKlog}
                />
              )}

              {tab === 'settings' && (
                <SettingsTab
                  status={status}
                  fanRules={fanRules}
                  cleanupItems={cleanupItems}
                  theme={theme}
                  lang={lang}
                  manualTemp={manualTemp}
                  alertTemp={alertTemp}
                  onSetTheme={setTheme}
                  onSetLang={setLang}
                  onSetFan={setFan}
                  onSetManualTemp={setManualTemp}
                  onSetAlertTemp={setAlertTemp}
                  onSaveFanRule={handleSaveFanRule}
                  onDeleteFanRule={handleDeleteFanRule}
                  onScanCleanup={handleScanCleanup}
                  onDeleteCleanupItem={handleDeleteCleanupItem}
                />
              )}
            </Suspense>
          </div>
        </div>
      </div>

      <PreviewModal
        isOpen={!!preview}
        onClose={() => setPreview(null)}
        preview={preview}
        onSave={handleSavePreview}
      />

      <CommandPalette
        isOpen={cmdOpen}
        onClose={() => setCmdOpen(false)}
        tabs={ALL_ITEMS}
        currentTab={tab}
        onSelectTab={setTab}
        lang={lang}
        icons={ICONS}
      />

      <MkdirModal
        isOpen={mkdirOpen}
        onClose={() => setMkdirOpen(false)}
        basePath={browsePath}
        onCreate={async (name) => {
          const res = await postJson('/api/files/mkdir', { path: joinPath(browsePath, name) });
          if (!res.ok) {
            showToast(res.error || 'Erro ao criar pasta');
            return false;
          }
          showToast('Pasta criada!');
          loadFiles();
          return true;
        }}
      />

      <ConfirmModal
        isOpen={!!confirmModal}
        onClose={() => setConfirmModal(null)}
        title={confirmModal?.title}
        message={confirmModal?.msg}
        onConfirm={confirmModal?.onConfirm}
        danger
      />

      <PromptModal
        isOpen={!!promptModal}
        onClose={() => setPromptModal(null)}
        title={promptModal?.title}
        label={promptModal?.label}
        btnLabel={promptModal?.btnLabel}
        onSubmit={promptModal?.onSubmit}
        initialValue={promptVal}
      />

      <QRCodeModal
        isOpen={qrOpen}
        onClose={() => setQrOpen(false)}
        url={qrUrl}
      />

      {toast && <div className="om-toast" role="status" aria-live="polite">{toast}</div>}
    </div>
  );
}
