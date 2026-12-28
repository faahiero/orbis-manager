import React, { useEffect, useRef, useState, Suspense, lazy } from 'react';
import { ICONS, NAV_GROUPS, ALL_ITEMS } from './constants';
import { useToast } from './hooks';
import { joinPath, fmtTime, fmtSize } from './utils/format';
import { MatrixChart } from './components/ui/MatrixChart';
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

function LoadingFallback() {
  return <div className="om-card" style={{ textAlign: 'center', padding: 40 }}>Carregando...</div>;
}

export default function App() {
  const [tab, setTab] = useState('home');
  const [lang, setLang] = useState('pt');
  const [theme, setTheme] = useState('dark');
  const [status, setStatus] = useState(null);
  const [lib, setLib] = useState({ apps: [], media: [], saves: [], logs: [] });
  const [online, setOnline] = useState(false);
  const [cmdOpen, setCmdOpen] = useState(false);
  const [cmdFilter, setCmdFilter] = useState('');
  const [powerOpen, setPowerOpen] = useState(false);
  const [notifyOpen, setNotifyOpen] = useState(false);

  const fallbackHostSim = window.location.hostname === '127.0.0.1' || window.location.hostname === 'localhost';
  const isHostSim = typeof status?.host_sim === 'boolean' ? status.host_sim : fallbackHostSim;
  const quickPaths = isHostSim ? ['.'] : ['/data', '/data/payloads', '/user/av_contents', '/mnt/usb0'];
  const [browsePath, setBrowsePath] = useState(fallbackHostSim ? '.' : '/data');
  const [entries, setEntries] = useState([]);
  const [pkgs, setPkgs] = useState([]);
  const [plugins, setPlugins] = useState([]);
  const [manualPkgPath, setManualPkgPath] = useState('');
  const [preview, setPreview] = useState(null);
  const [mkdirOpen, setMkdirOpen] = useState(false);
  const [mkdirName, setMkdirName] = useState('');
  const [promptModal, setPromptModal] = useState(null);
  const [promptVal, setPromptVal] = useState('');
  const [confirmModal, setConfirmModal] = useState(null);
  const [qrOpen, setQrOpen] = useState(false);
  const [qrUrl, setQrUrl] = useState('');
  const [postAction, setPostAction] = useState('none');
  const [fanRules, setFanRules] = useState([]);
  const [ruleTid, setRuleTid] = useState('');
  const [ruleMode, setRuleMode] = useState('cool');
  const [cleanupItems, setCleanupItems] = useState([]);
  const [klogText, setKlogText] = useState('');
  const [notifyText, setNotifyText] = useState('');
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
  const toastTimerRef = useRef(null);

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

  const fetchStatus = async () => {
    try {
      const r = await fetch('/api/status', { cache: 'no-store' });
      if (!r.ok) throw new Error('offline');
      const d = await r.json();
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
    } catch {
      setOnline(false);
    }
  };

  const fetchCoreLibrary = async () => {
    try {
      const r = await fetch('/api/library', { cache: 'no-store' });
      if (r.ok) setLib(await r.json());
    } catch {}
  };

  const fetchPkgs = async () => {
    try {
      const pr = await fetch('/api/pkg/list', { cache: 'no-store' });
      if (pr.ok) {
        const pd = await pr.json();
        setPkgs(pd.pkgs || []);
      }
    } catch {}
  };

  const fetchFanRules = async () => {
    try {
      const fr = await fetch('/api/fan/rules', { cache: 'no-store' });
      if (fr.ok) {
        const fd = await fr.json();
        setFanRules(fd.rules || []);
      }
    } catch {}
  };

  const fetchCleanup = async () => {
    try {
      const cr = await fetch('/api/cleanup/scan', { cache: 'no-store' });
      if (cr.ok) {
        const cd = await cr.json();
        setCleanupItems(cd.items || []);
      }
    } catch {}
  };

  const fetchPlugins = async () => {
    try {
      const plr = await fetch('/api/plugins', { cache: 'no-store' });
      if (plr.ok) {
        const pld = await plr.json();
        setPlugins(pld.plugins || []);
      }
    } catch {}
  };

  const fetchTabData = async (activeTab) => {
    const t = activeTab || tabRef.current;
    if (t === 'home' || t === 'saves' || t === 'media' || t === 'logs') {
      await fetchCoreLibrary();
    } else if (t === 'pkg') {
      await fetchPkgs();
    } else if (t === 'payloads') {
      await fetchPlugins();
    } else if (t === 'settings') {
      await Promise.all([fetchFanRules(), fetchCleanup()]);
    }
  };

  const fetchLibrary = async () => {
    await fetchTabData(tabRef.current);
  };

  const loadFiles = async (p) => {
    const target = p ?? browsePath;
    const r = await fetch('/api/files?path=' + encodeURIComponent(target), { cache: 'no-store' });
    const d = await r.json();
    if (!d.ok) {
      showToast(d.error || 'Erro ao abrir pasta');
      return;
    }
    setBrowsePath(d.path);
    setEntries(d.entries || []);
  };

  useEffect(() => {
    fetchTabData(tab);
    if (tab === 'files' && entries.length === 0) {
      loadFiles();
    }
  }, [tab]);

  useEffect(() => {
    fetchStatus();
    fetchCoreLibrary();
    const t1 = setInterval(fetchStatus, 2000);
    const t2 = setInterval(() => fetchTabData(tabRef.current), 15000);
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
    window.addEventListener('keydown', onKey);
    return () => {
      clearInterval(t1);
      clearInterval(t2);
      window.removeEventListener('keydown', onKey);
    };
  }, []);

  const openPreview = (full, name, sizeBytes = 0) => {
    const lower = name.toLowerCase();
    const url = `/api/files/download?path=${encodeURIComponent(full)}&inline=1`;
    if (/\.(png|jpg|jpeg|gif|webp)$/.test(lower)) {
      setPreview({ type: 'image', name, url });
    } else if (/\.(mp4|webm)$/.test(lower)) {
      setPreview({ type: 'video', name, url });
    } else if (/\.(txt|log|ini|json|md|c|h)$/.test(lower)) {
      if (sizeBytes > 512 * 1024) {
        showToast('Arquivo grande (> 512 KB): iniciando download');
        window.location.href = `/api/files/download?path=${encodeURIComponent(full)}`;
        return;
      }
      fetch(url).then((r) => r.text()).then((text) => setPreview({ type: 'text', name, path: full, text, edited: text }));
    } else {
      window.location.href = `/api/files/download?path=${encodeURIComponent(full)}`;
    }
  };

  const openQrModal = async () => {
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

  const cancelUpload = () => { if (xhrRef.current) xhrRef.current.abort(); };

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
    await fetch('/api/fan?' + params, { method: 'POST' });
    showToast('Perfil térmico atualizado');
    fetchStatus();
  };

  const powerAction = async (act, ask) => {
    setPowerOpen(false);
    const run = async () => {
      await fetch('/api/power?action=' + act, { method: 'POST' });
      showToast(`Comando ${act} enviado`);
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
    const r = await fetch('/api/payload/run?name=' + encodeURIComponent(name), { method: 'POST' });
    const d = await r.json();
    showToast(d.ok ? `Payload iniciado: ${name}` : d.error || 'Erro');
  };

  const saveAutoload = async (seq) => {
    setAutoloadSeq(seq);
    await fetch('/api/autoload/save?list=' + encodeURIComponent(seq.join(',')), { method: 'POST' });
    showToast('Autoloader salvo');
  };

  const installPkg = async (pkgPath) => {
    const r = await fetch(`/api/pkg/install?path=${encodeURIComponent(pkgPath)}&post=${postAction}`, { method: 'POST' });
    const d = await r.json();
    showToast(d.ok ? 'PKG adicionado à fila!' : (d.error || 'Erro ao iniciar instalação'));
    fetchStatus();
  };

  const launchApp = async (titleId) => {
    const r = await fetch('/api/app/launch?title_id=' + encodeURIComponent(titleId), { method: 'POST' });
    const d = await r.json();
    showToast(d.ok ? `Abrindo ${titleId}...` : `Erro ao abrir (${d.code || ''})`);
  };

  const killApp = async (titleId) => {
    const r = await fetch('/api/app/kill?title_id=' + encodeURIComponent(titleId), { method: 'POST' });
    const d = await r.json();
    showToast(d.ok ? `Fechado: ${titleId}` : `Erro ao fechar (${d.code || ''})`);
  };

  const uninstallApp = (titleId, titleName) => {
    setConfirmModal({
      title: 'Desinstalar Aplicativo',
      msg: `Desinstalar ${titleName} (${titleId})?`,
      onConfirm: async () => {
        const r = await fetch('/api/app/uninstall?title_id=' + encodeURIComponent(titleId), { method: 'POST' });
        const d = await r.json();
        showToast(d.ok ? `Desinstalado: ${titleId}` : `Erro ao desinstalar (${d.code || ''})`);
        fetchLibrary();
      },
    });
  };

  const uploadAndInstallPkg = (e) => {
    const f = e.target.files?.[0];
    e.target.value = '';
    if (!f) return;
    const dest = isHostSim ? `./${f.name}` : `/data/${f.name}`;
    startUploadXhr(f, dest, async () => {
      showToast('PKG enviado! Enfileirando instalação...');
      await installPkg(dest);
      fetchLibrary();
    });
  };

  const ejectUsb = async (mp) => {
    const r = await fetch('/api/usb/eject?mount=' + encodeURIComponent(mp), { method: 'POST' });
    const d = await r.json();
    showToast(d.ok ? `${mp} pronto para remover!` : (d.error || 'Erro ao ejetar USB'));
    fetchStatus();
  };

  const fetchKlog = async () => {
    const r = await fetch('/api/klog', { cache: 'no-store' });
    if (r.ok) {
      const d = await r.json();
      setKlogText(d.klog || '');
    }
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
        const r = await fetch(`/api/files/copy?from=${encodeURIComponent(full)}&to=${encodeURIComponent(dest)}`, { method: 'POST' });
        const d = await r.json();
        showToast(d.ok ? 'Arquivo copiado!' : (d.error || 'Erro ao copiar'));
        loadFiles();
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
        const r = await fetch(`/api/files/rename?from=${encodeURIComponent(full)}&to=${encodeURIComponent(dest)}`, { method: 'POST' });
        const d = await r.json();
        showToast(d.ok ? 'Renomeado!' : (d.error || 'Erro ao renomear'));
        loadFiles();
      },
    });
  };

  const handleDeleteClick = (full) => {
    setConfirmModal({
      title: 'Apagar Arquivo / Pasta',
      msg: `Tem certeza que deseja apagar ${full}?`,
      onConfirm: async () => {
        const r = await fetch('/api/files/delete?path=' + encodeURIComponent(full), { method: 'POST' });
        const d = await r.json();
        showToast(d.ok ? 'Removido' : d.error || 'Erro');
        loadFiles();
      },
    });
  };

  const handleSavePreview = async (path, content) => {
    const r = await fetch('/api/files/save?path=' + encodeURIComponent(path), { method: 'POST', body: content });
    const d = await r.json();
    showToast(d.ok ? 'Arquivo salvo!' : (d.error || 'Erro ao salvar'));
    if (d.ok) loadFiles();
  };

  const handleClearQueue = async () => {
    await fetch('/api/pkg/queue/clear', { method: 'POST' });
    showToast('Fila limpa');
    fetchStatus();
  };

  const handleTogglePlugin = async (name, enabled) => {
    const r = await fetch(`/api/plugins/toggle?name=${encodeURIComponent(name)}&enabled=${enabled}`, { method: 'POST' });
    const d = await r.json();
    showToast(d.ok ? `${name} ${enabled ? 'ativado' : 'desativado'}` : (d.error || 'Erro'));
    fetchLibrary();
  };

  const handleRunAutoloader = async () => {
    const r = await fetch('/api/autoload/run', { method: 'POST' });
    const d = await r.json();
    showToast(`Autoloader executou ${d.ran || 0} payload(s)`);
  };

  const handleAutoBackupToggle = async () => {
    const next = status?.auto_backup_saves ? 0 : 1;
    await fetch('/api/saves/autobackup', {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
      body: `enabled=${next}`,
    });
    showToast(next ? 'Backup automático ao fechar jogo: ON' : 'Backup automático: OFF');
    fetchStatus();
  };

  const handleSaveFanRule = async (tid, mode) => {
    await fetch(`/api/fan/rules?title_id=${encodeURIComponent(tid)}&mode=${mode}`, { method: 'POST' });
    showToast('Regra salva');
    fetchLibrary();
  };

  const handleDeleteFanRule = async (tid) => {
    await fetch(`/api/fan/rules?title_id=${encodeURIComponent(tid)}&mode=delete`, { method: 'POST' });
    fetchLibrary();
  };

  const handleScanCleanup = async () => {
    await fetchCleanup();
  };

  const handleDeleteCleanupItem = async (path) => {
    setConfirmModal({
      title: 'Limpar Arquivo',
      msg: `Apagar ${path}?`,
      onConfirm: async () => {
        await fetch('/api/files/delete?path=' + encodeURIComponent(path), { method: 'POST' });
        showToast('Removido');
        fetchLibrary();
      },
    });
  };

  const handlePostActionChange = (action) => {
    setPostAction(action);
    fetch('/api/pkg/post?action=' + action, { method: 'POST' });
  };

  const handleAutoDeleteToggle = async () => {
    const next = status?.pkg_job?.auto_delete ? 0 : 1;
    await fetch(`/api/pkg/autodelete?enabled=${next}`, { method: 'POST' });
    showToast(next ? 'Auto-apagar .pkg ativado (/data)' : 'Auto-apagar .pkg desativado');
    fetchStatus();
  };

  const handleSendNotify = (msg) => {
    fetch('/api/notify?msg=' + encodeURIComponent(msg), { method: 'POST' });
    showToast('Notificação enviada para a TV');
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
                className={`om-nav-item ${tab === item.id ? 'active' : ''}`}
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
          <button className="om-qr-btn" onClick={openQrModal}>Mostrar QR Code</button>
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

          <div className="om-top-right">
            <button className="om-btn" onClick={() => setTheme(theme === 'dark' ? 'light' : 'dark')} title="Tema Claro/Escuro">
              {theme === 'dark' ? '☀️ Claro' : '🌙 Escuro'}
            </button>
            <input
              className="om-search"
              placeholder="Buscar jogos (Ctrl+K)..."
              value={appSearch}
              onChange={(e) => setAppSearch(e.target.value)}
              onFocus={() => { if (tab !== 'home') setTab('home'); }}
            />
            <button className="om-btn" onClick={() => setCmdOpen(true)}>Ctrl+K</button>
            <button className="om-icon-btn" onClick={() => setLang(lang === 'pt' ? 'en' : 'pt')} title="Idioma">
              <span style={{ fontSize: 11, fontWeight: 700 }}>{lang.toUpperCase()}</span>
            </button>
            <NotifyModal isOpen={notifyOpen} onClose={() => setNotifyOpen(false)} onSend={handleSendNotify} message={notifyText} />
            <PowerDropdown
              isOpen={powerOpen}
              onClose={() => setPowerOpen(false)}
              onReboot={() => powerAction('reboot', true)}
              onExit={() => powerAction('exit', true)}
              onBuzzer={() => powerAction('buzzer', false)}
            />
            <button className="om-icon-btn" onClick={() => { setNotifyOpen(!notifyOpen); setPowerOpen(false); }} title="Notificações TV">🔔</button>
            <button className="om-icon-btn" onClick={() => { setPowerOpen(!powerOpen); setNotifyOpen(false); }} title="Energia">⏻</button>
          </div>
        </header>

        <div className="om-scroll" onClick={() => { if (powerOpen) setPowerOpen(false); if (notifyOpen) setNotifyOpen(false); }}>
          <div className="om-container">
            <Suspense fallback={<LoadingFallback />}>
              {uploadState && (
                <UploadModal
                  isOpen={true}
                  onClose={cancelUpload}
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
                  onRefresh={fetchLibrary}
                  onEjectUsb={ejectUsb}
                />
              )}

              {tab === 'files' && (
                <FilesTab
                  quickPaths={quickPaths}
                  browsePath={browsePath}
                  entries={entries}
                  onQuickPathClick={loadFiles}
                  onPathChange={(e) => setBrowsePath(e.target.value)}
                  onGoClick={() => loadFiles(browsePath)}
                  onUpClick={() => {
                    if (browsePath === '/' || browsePath === '.') return;
                    const idx = browsePath.lastIndexOf('/');
                    loadFiles(idx > 0 ? browsePath.slice(0, idx) : '/');
                  }}
                  onMkdirClick={() => { setMkdirName(''); setMkdirOpen(true); }}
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
                  status={status}
                  postAction={postAction}
                  manualPkgPath={manualPkgPath}
                  onRefresh={fetchLibrary}
                  onUploadAndInstall={uploadAndInstallPkg}
                  onPostActionChange={handlePostActionChange}
                  onAutoDeleteToggle={handleAutoDeleteToggle}
                  onManualPathChange={(e) => setManualPkgPath(e.target.value)}
                  onInstallPkg={installPkg}
                  onClearQueue={handleClearQueue}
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
                  ruleTid={ruleTid}
                  ruleMode={ruleMode}
                  onSetTheme={setTheme}
                  onSetLang={setLang}
                  onSetFan={setFan}
                  onSetManualTemp={setManualTemp}
                  onSetAlertTemp={setAlertTemp}
                  onSaveFanRule={handleSaveFanRule}
                  onDeleteFanRule={handleDeleteFanRule}
                  onScanCleanup={handleScanCleanup}
                  onDeleteCleanupItem={handleDeleteCleanupItem}
                  onRefresh={fetchLibrary}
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
        onClose={() => { setCmdOpen(false); setCmdFilter(''); }}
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
          const r = await fetch('/api/files/mkdir?path=' + encodeURIComponent(joinPath(browsePath, name)), { method: 'POST' });
          const d = await r.json();
          showToast(d.ok ? 'Pasta criada!' : (d.error || 'Erro ao criar pasta'));
          loadFiles();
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

      {toast && <div className="om-toast">{toast}</div>}
    </div>
  );
}