import React, { useEffect, useRef, useState } from 'react';
import QRCode from 'qrcode';

const ICONS = {
  home: (
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.9">
      <path d="M4 11.5 12 4l8 7.5" strokeLinecap="round" strokeLinejoin="round" />
      <path d="M6 10v9a1 1 0 0 0 1 1h3v-5.5h4V20h3a1 1 0 0 0 1-1v-9" strokeLinecap="round" strokeLinejoin="round" />
    </svg>
  ),
  files: (
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.9">
      <path d="M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V7Z" />
    </svg>
  ),
  pkg: (
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.9">
      <path d="M12 3v11" strokeLinecap="round" />
      <path d="m7.5 9.5 4.5 4.5 4.5-4.5" strokeLinecap="round" strokeLinejoin="round" />
      <path d="M4 16v3a1 1 0 0 0 1 1h14a1 1 0 0 0 1-1v-3" strokeLinecap="round" strokeLinejoin="round" />
    </svg>
  ),
  payloads: (
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.9">
      <path d="M13 2 4 14h6l-1 8 9-12h-6l1-8Z" strokeLinejoin="round" />
    </svg>
  ),
  autoloader: (
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.9">
      <path d="M12 3v8" strokeLinecap="round" />
      <path d="M7.5 6.5a7 7 0 1 0 9 0" strokeLinecap="round" />
    </svg>
  ),
  saves: (
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.9">
      <path d="M5 4h11l3 3v13a1 1 0 0 1-1 1H5a1 1 0 0 1-1-1V5a1 1 0 0 1 1-1Z" strokeLinejoin="round" />
      <path d="M8 4v5h7V4M8 14h8v6H8v-6Z" strokeLinejoin="round" />
    </svg>
  ),
  media: (
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.9">
      <rect x="3" y="5" width="18" height="14" rx="2" />
      <circle cx="9" cy="10" r="1.6" />
      <path d="m4 17 5-4.5 3.5 3 3-2.5L20 17" strokeLinecap="round" strokeLinejoin="round" />
    </svg>
  ),
  processes: (
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.9">
      <path d="M4 6h16M4 12h10M4 18h13" strokeLinecap="round" />
    </svg>
  ),
  logs: (
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.9">
      <rect x="3" y="4" width="18" height="16" rx="2" />
      <path d="m7 10 3 2-3 2M13 14h4" strokeLinecap="round" strokeLinejoin="round" />
    </svg>
  ),
  settings: (
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.9">
      <circle cx="12" cy="12" r="3" />
      <path d="M19.4 15a1.7 1.7 0 0 0 .3 1.8l.1.1a2 2 0 1 1-2.8 2.8l-.1-.1a1.7 1.7 0 0 0-1.8-.3 1.7 1.7 0 0 0-1 1.5V21a2 2 0 1 1-4 0v-.1a1.7 1.7 0 0 0-1-1.5 1.7 1.7 0 0 0-1.8.3l-.1.1a2 2 0 1 1-2.8-2.8l.1-.1a1.7 1.7 0 0 0 .3-1.8 1.7 1.7 0 0 0-1.5-1H3a2 2 0 1 1 0-4h.1a1.7 1.7 0 0 0 1.5-1 1.7 1.7 0 0 0-.3-1.8l-.1-.1a2 2 0 1 1 2.8-2.8l.1.1a1.7 1.7 0 0 0 1.8.3h.1a1.7 1.7 0 0 0 1-1.5V3a2 2 0 1 1 4 0v.1a1.7 1.7 0 0 0 1 1.5 1.7 1.7 0 0 0 1.8-.3l.1-.1a2 2 0 1 1 2.8 2.8l-.1.1a1.7 1.7 0 0 0-.3 1.8v.1a1.7 1.7 0 0 0 1.5 1H21a2 2 0 1 1 0 4h-.1a1.7 1.7 0 0 0-1.5 1Z" />
    </svg>
  ),
};

const NAV_GROUPS = [
  {
    pt: 'Menu principal',
    en: 'Main menu',
    items: [
      { id: 'home', pt: 'Visão Geral', en: 'Overview' },
      { id: 'files', pt: 'Arquivos', en: 'Files' },
      { id: 'pkg', pt: 'Instalar PKG', en: 'Install PKG' },
      { id: 'payloads', pt: 'Payloads', en: 'Payloads' },
      { id: 'autoloader', pt: 'Autoloader', en: 'Autoloader' },
      { id: 'logs', pt: 'Logs & klog', en: 'Logs & klog' },
    ],
  },
  {
    pt: 'Sistema',
    en: 'System',
    items: [
      { id: 'saves', pt: 'Saves', en: 'Save Backups' },
      { id: 'media', pt: 'Mídia', en: 'Media' },
      { id: 'processes', pt: 'Processos', en: 'Processes' },
      { id: 'settings', pt: 'Configurações', en: 'Settings' },
    ],
  },
];

const ALL_ITEMS = NAV_GROUPS.flatMap((g) => g.items);

function fmtTime(s) {
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  const sec = s % 60;
  return [h, m, sec].map((v) => String(v).padStart(2, '0')).join(':');
}

function fmtSize(b) {
  if (b >= 1073741824) return (b / 1073741824).toFixed(2) + ' GB';
  if (b >= 1048576) return (b / 1048576).toFixed(1) + ' MB';
  if (b >= 1024) return (b / 1024).toFixed(1) + ' KB';
  return b + ' B';
}

function MatrixChart({ history }) {
  const cols = 24;
  const rows = 10;
  const padded = Array.from({ length: cols }, (_, i) => {
    const idx = history.length - cols + i;
    return idx >= 0 ? history[idx] : 0;
  });

  return (
    <div className="om-matrix">
      {padded.map((temp, ci) => {
        const filled = temp > 0 ? Math.max(1, Math.min(rows, Math.round(((temp - 40) / 45) * rows))) : 0;
        const cls = temp >= 78 ? 'err' : temp >= 70 ? 'warn' : 'on';
        return (
          <div key={ci} className="om-matrix-col" title={temp > 0 ? `${temp} °C` : ''}>
            {Array.from({ length: rows }, (_, ri) => (
              <div key={ri} className={`om-cell ${ri < filled ? cls : ''}`} />
            ))}
          </div>
        );
      })}
    </div>
  );
}

export default function App() {
  const [tab, setTab] = useState('home');
  const [lang, setLang] = useState('pt');
  const [theme, setTheme] = useState('dark');
  const [status, setStatus] = useState(null);
  const [lib, setLib] = useState({ apps: [], media: [], saves: [], logs: [] });
  const [online, setOnline] = useState(false);
  const [toastMsg, setToastMsg] = useState('');
  const [cmdOpen, setCmdOpen] = useState(false);
  const [cmdFilter, setCmdFilter] = useState('');
  const [powerOpen, setPowerOpen] = useState(false);
  const [notifyOpen, setNotifyOpen] = useState(false);

  const isHostSim = window.location.hostname === '127.0.0.1' || window.location.hostname === 'localhost';
  const quickPaths = isHostSim ? ['.'] : ['/data', '/data/payloads', '/user/av_contents', '/mnt/usb0'];
  const [browsePath, setBrowsePath] = useState(isHostSim ? '.' : '/data');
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
  const [qrSvg, setQrSvg] = useState('');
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
  const fanSyncedRef = useRef(false);
  const xhrRef = useRef(null);
  const toastTimerRef = useRef(null);

  useEffect(() => {
    if (theme === 'dark') {
      document.documentElement.setAttribute('data-pmgr-theme', 'dark');
    } else {
      document.documentElement.removeAttribute('data-pmgr-theme');
    }
  }, [theme]);

  const showToast = (m) => {
    if (toastTimerRef.current) clearTimeout(toastTimerRef.current);
    setToastMsg(m);
    toastTimerRef.current = setTimeout(() => setToastMsg(''), 2800);
  };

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
      if (Array.isArray(d.autoload)) setAutoloadSeq(d.autoload);
    } catch {
      setOnline(false);
    }
  };

  const fetchLibrary = async () => {
    try {
      const r = await fetch('/api/library', { cache: 'no-store' });
      if (r.ok) setLib(await r.json());
      const pr = await fetch('/api/pkg/list', { cache: 'no-store' });
      if (pr.ok) {
        const pd = await pr.json();
        setPkgs(pd.pkgs || []);
      }
      const fr = await fetch('/api/fan/rules', { cache: 'no-store' });
      if (fr.ok) {
        const fd = await fr.json();
        setFanRules(fd.rules || []);
      }
      const cr = await fetch('/api/cleanup/scan', { cache: 'no-store' });
      if (cr.ok) {
        const cd = await cr.json();
        setCleanupItems(cd.items || []);
      }
      const plr = await fetch('/api/plugins', { cache: 'no-store' });
      if (plr.ok) {
        const pld = await plr.json();
        setPlugins(pld.plugins || []);
      }
    } catch {}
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

  // Auto-escala: ajusta zoom sem nunca reduzir abaixo de 1.05
  const fitTimer = useRef(null);
  const fitScale = () => {
    const root = document.documentElement;
    const sc = document.querySelector('.om-scroll');
    if (!sc) return;
    let z = 1.35;
    root.style.setProperty('--z', z);
    while (z > 1.05 && (sc.scrollHeight > sc.clientHeight + 1 || sc.scrollWidth > sc.clientWidth + 1)) {
      z = Math.round((z - 0.02) * 100) / 100;
      root.style.setProperty('--z', z);
    }
    try { localStorage.setItem('om_zoom', String(z)); } catch {}
  };
  useEffect(() => {
    const run = () => {
      clearTimeout(fitTimer.current);
      if (tab === 'home') {
        fitTimer.current = setTimeout(fitScale, 60);
      } else {
        let z = 1.08;
        try { z = Math.max(1.06, parseFloat(localStorage.getItem('om_zoom')) || 1.08); } catch {}
        document.documentElement.style.setProperty('--z', z);
      }
    };
    run();
    window.addEventListener('resize', run);
    return () => { window.removeEventListener('resize', run); clearTimeout(fitTimer.current); };
  }, [tab, status?.disks?.length, lib.apps.length]);

  useEffect(() => {
    fetchStatus();
    fetchLibrary();
    loadFiles();
    const t1 = setInterval(fetchStatus, 2000);
    const t2 = setInterval(fetchLibrary, 6000);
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

  const joinPath = (base, name) => (base === '.' ? `./${name}` : base === '/' ? `/${name}` : `${base.replace(/\/+$/, '')}/${name}`);

  const openPreview = (full, name, sizeBytes = 0) => {
    const lower = name.toLowerCase();
    const url = `/api/files/download?path=${encodeURIComponent(full)}&inline=1`;
    if (/\.(png|jpg|jpeg|gif|webp)$/.test(lower)) {
      setPreview({ type: 'image', name, url });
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
    const svg = await QRCode.toString(url, { type: 'svg', margin: 1, width: 220 });
    setQrSvg(svg);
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
            <button className="om-icon-btn" onClick={() => { setNotifyOpen(!notifyOpen); setPowerOpen(false); }} title="Notificações TV">
              🔔
            </button>
            <button className="om-icon-btn" onClick={() => { setPowerOpen(!powerOpen); setNotifyOpen(false); }} title="Energia">
              ⏻
            </button>

            {notifyOpen && (
              <div className="om-dropdown" style={{ width: 290, padding: 12 }}>
                <div className="om-kpi-top" style={{ marginBottom: 8 }}>Notificação na TV</div>
                <form onSubmit={(e) => {
                  e.preventDefault();
                  fetch('/api/notify?msg=' + encodeURIComponent(notifyText));
                  setNotifyText('');
                  setNotifyOpen(false);
                  showToast('Notificação enviada para a TV');
                }} style={{ display: 'flex', gap: 6 }}>
                  <input className="om-input" value={notifyText} onChange={(e) => setNotifyText(e.target.value)} placeholder="Mensagem na TV..." style={{ flex: 1, minWidth: 0 }} />
                  <button type="submit" className="om-btn primary">Enviar</button>
                </form>
              </div>
            )}

            {powerOpen && (
              <div className="om-dropdown">
                <button className="om-drop-item" onClick={() => powerAction('buzzer', false)}>🔊 Tocar Bip (PS4 Slim)</button>
                <button className="om-drop-item danger" onClick={() => powerAction('reboot', true)}>🔄 Reiniciar Console</button>
                <button className="om-drop-item danger" onClick={() => powerAction('exit', true)}>⏹ Encerrar Orbis Manager</button>
              </div>
            )}
          </div>
        </header>

        <div className="om-scroll" onClick={() => { if (powerOpen) setPowerOpen(false); if (notifyOpen) setNotifyOpen(false); }}>
          <div className="om-container">
            {uploadState && (
              <div className="om-card" style={{ borderColor: 'var(--blue)' }}>
                <div className="om-card-head" style={{ marginBottom: 8 }}>
                  <span className="om-card-label" style={{ color: 'var(--text)' }}>Enviando: {uploadState.name}</span>
                  <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
                    <span className="om-pill blue mono">{uploadState.pct}% • {uploadState.speedMbps.toFixed(1)} MB/s</span>
                    <button className="om-btn danger" onClick={cancelUpload}>Cancelar</button>
                  </div>
                </div>
                <div className="om-bar">
                  <div className="om-bar-fill" style={{ width: `${uploadState.pct}%` }} />
                </div>
                <div className="mono" style={{ fontSize: 11.5, color: 'var(--muted)', marginTop: 6 }}>
                  {fmtSize(uploadState.loaded)} / {fmtSize(uploadState.total)}
                </div>
              </div>
            )}

            {tab === 'home' && (
              <>
                <div className="om-page-head">
                  <div>
                    <div style={{ fontSize: 12.5, color: 'var(--muted)' }}>
                      PS4 Slim — {status?.active_title && status.active_title !== 'Menu / XMB' ? `${status.active_title} em execução` : 'Menu / XMB ativo'}
                    </div>
                    <h1 className="om-page-title">Visão Geral do Servidor</h1>
                  </div>
                  <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
                    <span className="om-btn mono">Sessão {fmtTime(status?.uptime_s || 0)}</span>
                    <button className="om-btn primary" onClick={() => setTab('pkg')}>+ Instalar PKG</button>
                  </div>
                </div>

                <div className="om-kpi-grid">
                  <div className="om-card">
                    <div className="om-kpi-top">APU Temp</div>
                    <div className="om-kpi-mid">
                      <div className="om-kpi-val mono">{status?.temp_c ?? '--'}<span className="om-kpi-unit">°C</span></div>
                      <div className="om-spark">
                        {(hist.length ? hist.slice(-6) : [45, 52, 50, 60, 62, 63]).map((v, idx) => (
                          <span key={idx} className={idx >= 4 ? 'hi' : ''} style={{ height: `${Math.max(25, Math.min(100, v))}%` }} />
                        ))}
                      </div>
                    </div>
                    <div className="om-kpi-foot"><span>Min {minT}° • Max {maxT}°</span><strong>APU SoC</strong></div>
                  </div>

                  <div className="om-card">
                    <div className="om-kpi-top">Memória RAM</div>
                    <div className="om-kpi-mid">
                      <div className="om-kpi-val mono">
                        {status?.memory ? (status.memory.used_mb / 1024).toFixed(2) : '--'}
                        <span className="om-kpi-unit">GB</span>
                      </div>
                      <div className="om-spark">
                        <span style={{ height: '30%' }} /><span style={{ height: '42%' }} /><span style={{ height: '36%' }} />
                        <span className="hi" style={{ height: '55%' }} /><span className="hi" style={{ height: '48%' }} />
                        <span className="hi" style={{ height: `${Math.max(20, Math.min(100, status?.memory?.used_pct || 25))}%` }} />
                      </div>
                    </div>
                    <div className="om-kpi-foot">
                      <span>{status?.memory ? `${status.memory.used_mb.toFixed(0)} / ${status.memory.total_mb} MB (${status.memory.used_pct.toFixed(0)}%)` : '--'}</span>
                      <strong>{status?.process_count || 0} proc.</strong>
                    </div>
                  </div>

                  <div className="om-card">
                    <div className="om-kpi-top">Fan Target</div>
                    <div className="om-kpi-mid">
                      <div className="om-kpi-val mono">{status?.fan?.target_temp ?? '--'}<span className="om-kpi-unit">°C</span></div>
                      <div className="om-spark">
                        <span style={{ height: '55%' }} /><span style={{ height: '55%' }} /><span style={{ height: '60%' }} />
                        <span className="hi" style={{ height: '72%' }} /><span className="hi" style={{ height: '72%' }} /><span className="hi" style={{ height: '75%' }} />
                      </div>
                    </div>
                    <div className="om-kpi-foot"><span>Alerta {status?.fan?.alert_temp ?? '--'}°C</span><strong>Modo {status?.fan?.mode || '--'}</strong></div>
                  </div>

                  <div className="om-card">
                    <div className="om-kpi-top">Disco Livre</div>
                    <div className="om-kpi-mid">
                      <div className="om-kpi-val mono">{mainDisk ? mainDisk.free_gb.toFixed(0) : '--'}<span className="om-kpi-unit">GB</span></div>
                      <div className="om-spark">
                        <span style={{ height: '65%' }} /><span style={{ height: '65%' }} /><span style={{ height: '62%' }} />
                        <span className="hi" style={{ height: '62%' }} /><span className="hi" style={{ height: '62%' }} /><span className="hi" style={{ height: '62%' }} />
                      </div>
                    </div>
                    <div className="om-kpi-foot"><span>de {mainDisk ? mainDisk.total_gb.toFixed(0) : '--'} GB</span><strong>{mainDisk ? mainDisk.mount : '/user'}</strong></div>
                  </div>
                </div>

                <div className="om-grid-2">
                  <div className="om-card">
                    <div className="om-card-head">
                      <span className="om-card-label">Tendência Térmica (Últimas 24 amostras)</span>
                      <span className="om-pill mono">{status?.temp_c ?? '--'} °C</span>
                    </div>
                    <MatrixChart history={hist} />
                  </div>

                  <div className="om-card">
                    <div className="om-card-head">
                      <span className="om-card-label">Uso do Volume Principal</span>
                      <span className="om-pill">{mainDisk ? mainDisk.mount : '/user'}</span>
                    </div>
                    <div className="mono" style={{ fontSize: 18, fontWeight: 700 }}>
                      {mainDisk ? (mainDisk.total_gb - mainDisk.free_gb).toFixed(1) : '--'}
                      <span style={{ fontSize: 12.5, color: 'var(--muted)', fontWeight: 500 }}> de {mainDisk ? mainDisk.total_gb.toFixed(1) : '--'} GB usados</span>
                    </div>
                    <div className="om-donut-wrap">
                      <svg width="106" height="106" viewBox="0 0 36 36">
                        <circle cx="18" cy="18" r="14" fill="none" stroke="var(--cell-off)" strokeWidth="4" />
                        <circle cx="18" cy="18" r="14" fill="none" stroke="var(--blue)" strokeWidth="4"
                          strokeDasharray={`${diskPct} ${100 - diskPct}`} strokeDashoffset="25" strokeLinecap="round" />
                        <text x="18" y="18.5" textAnchor="middle" fill="var(--text)" fontSize="6.5" fontWeight="700">{diskPct}%</text>
                        <text x="18" y="23" textAnchor="middle" fill="var(--muted)" fontSize="3.4">usado</text>
                      </svg>
                      <div className="om-legend">
                        <div className="om-legend-row"><span><span className="om-dot" style={{ background: 'var(--blue)' }} />Ocupado</span><strong className="mono">{mainDisk ? (mainDisk.total_gb - mainDisk.free_gb).toFixed(1) : '--'} GB</strong></div>
                        <div className="om-legend-row"><span><span className="om-dot" style={{ background: 'var(--cell-off)' }} />Livre</span><strong className="mono">{mainDisk ? mainDisk.free_gb.toFixed(1) : '--'} GB</strong></div>
                        <div className="om-legend-row"><span><span className="om-dot" style={{ background: 'var(--ok)' }} />Apps / Jogos</span><strong className="mono">{lib.apps.length}</strong></div>
                      </div>
                    </div>
                  </div>
                </div>

                <div className="om-grid-2">
                  <div className="om-card">
                    <div className="om-card-head">
                      <span className="om-card-label">Jogos &amp; Apps no Disco ({filteredApps.length})</span>
                      <button className="om-btn" style={{ padding: '4px 10px', fontSize: 11.5 }} onClick={() => setTab('files')}>Gerenciador</button>
                    </div>
                    {filteredApps.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhum app encontrado</div> : (
                      <div className="om-table-wrap">
                        <table className="om-table">
                          <thead><tr><th>Título</th><th>Title ID</th><th>Versão</th><th>Ações</th></tr></thead>
                          <tbody>
                            {filteredApps.map((a, i) => (
                              <tr key={i}>
                                <td>
                                  <div style={{ display: 'flex', alignItems: 'center', gap: 10 }}>
                                    <img
                                      src={`/api/app/icon?tid=${encodeURIComponent(a.title_id)}`}
                                      alt=""
                                      style={{ width: 38, height: 38, borderRadius: 8, objectFit: 'cover', background: 'var(--panel-2)', border: '1px solid var(--border)', flexShrink: 0 }}
                                      onError={(e) => { e.currentTarget.style.display = 'none'; }}
                                    />
                                    <strong>{a.title}</strong>
                                  </div>
                                </td>
                                <td className="mono">{a.title_id}</td>
                                <td className="mono">v{a.version}</td>
                                <td style={{ display: 'flex', gap: 6 }}>
                                  <button className="om-btn" style={{ padding: '3px 8px', fontSize: 11.5 }} onClick={() => launchApp(a.title_id)}>Abrir</button>
                                  <button className="om-btn" style={{ padding: '3px 8px', fontSize: 11.5 }} onClick={() => killApp(a.title_id)}>Fechar</button>
                                  <button className="om-btn danger" style={{ padding: '3px 8px', fontSize: 11.5 }} onClick={() => uninstallApp(a.title_id, a.title)}>Desinstalar</button>
                                </td>
                              </tr>
                            ))}
                          </tbody>
                        </table>
                      </div>
                    )}
                  </div>

                  <div className="om-card">
                    <div className="om-card-head">
                      <span className="om-card-label">Armazenamento ({(status?.disks || []).length})</span>
                    </div>
                    {(status?.disks || []).map((d, i) => (
                      <div key={i} style={{ marginBottom: 14 }}>
                        <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', fontSize: 12.5 }}>
                          <span><strong>{d.mount}</strong> <span style={{ color: 'var(--muted)' }}>({d.fs})</span></span>
                          <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
                            <span className="mono" style={{ color: 'var(--muted)' }}>{d.free_gb.toFixed(1)} GB livres</span>
                            {d.mount.startsWith('/mnt/usb') && (
                              <button className="om-btn" style={{ padding: '2px 8px', fontSize: 11 }} onClick={() => ejectUsb(d.mount)}>Ejetar</button>
                            )}
                          </div>
                        </div>
                        <div className="om-bar"><div className="om-bar-fill" style={{ width: `${Math.min(100, d.used_pct)}%` }} /></div>
                      </div>
                    ))}
                  </div>
                </div>
              </>
            )}

            {tab === 'files' && (
              <div className="om-card">
                <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap', marginBottom: 10 }}>
                  {quickPaths.map((p) => (
                    <button key={p} className="om-btn" onClick={() => loadFiles(p)}>{p}</button>
                  ))}
                </div>
                <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', marginBottom: 14 }}>
                  <input className="om-input mono" value={browsePath} onChange={(e) => setBrowsePath(e.target.value)} style={{ flex: 1, minWidth: 160 }} />
                  <button className="om-btn" onClick={() => loadFiles(browsePath)}>Ir</button>
                  <button className="om-btn" onClick={() => {
                    if (browsePath === '/' || browsePath === '.') return;
                    const idx = browsePath.lastIndexOf('/');
                    loadFiles(idx > 0 ? browsePath.slice(0, idx) : '/');
                  }}>Subir</button>
                  <button className="om-btn" onClick={() => { setMkdirName(''); setMkdirOpen(true); }}>Nova Pasta</button>
                  <label className="om-btn primary">
                    Upload <input type="file" style={{ display: 'none' }} onChange={uploadFile} />
                  </label>
                </div>
                <div className="om-table-wrap">
                  <table className="om-table">
                    <thead><tr><th>Nome</th><th>Tamanho</th><th>Ações</th></tr></thead>
                    <tbody>
                      {entries.map((e, i) => {
                        const full = joinPath(browsePath, e.name);
                        return (
                          <tr key={i}>
                            <td className="mono">{e.is_dir ? '📁 ' : '📄 '}{e.name}</td>
                            <td className="mono">{e.is_dir ? '-' : fmtSize(e.size)}</td>
                            <td style={{ display: 'flex', gap: 6, flexWrap: 'wrap' }}>
                              {e.is_dir ? (
                                <>
                                  <button className="om-btn" onClick={() => loadFiles(full)}>Abrir</button>
                                  <a className="om-btn" href={'/api/files/zip?path=' + encodeURIComponent(full)}>Baixar .zip</a>
                                </>
                              ) : (
                                <>
                                  <button className="om-btn" onClick={() => openPreview(full, e.name, e.size)}>Preview</button>
                                  <a className="om-btn" href={'/api/files/download?path=' + encodeURIComponent(full)}>Baixar</a>
                                  <button className="om-btn" onClick={() => {
                                    setPromptVal(full + '.bak');
                                    setPromptModal({
                                      title: 'Copiar Arquivo',
                                      label: `Origem: ${full}`,
                                      btn: 'Copiar',
                                      onSubmit: async (dest) => {
                                        const r = await fetch(`/api/files/copy?from=${encodeURIComponent(full)}&to=${encodeURIComponent(dest)}`, { method: 'POST' });
                                        const d = await r.json();
                                        showToast(d.ok ? 'Arquivo copiado!' : (d.error || 'Erro ao copiar'));
                                        loadFiles();
                                      },
                                    });
                                  }}>Copiar</button>
                                </>
                              )}
                              <button className="om-btn" onClick={() => {
                                setPromptVal(full);
                                setPromptModal({
                                  title: 'Renomear / Mover',
                                  label: `Atual: ${full}`,
                                  btn: 'Salvar',
                                  onSubmit: async (dest) => {
                                    const r = await fetch(`/api/files/rename?from=${encodeURIComponent(full)}&to=${encodeURIComponent(dest)}`, { method: 'POST' });
                                    const d = await r.json();
                                    showToast(d.ok ? 'Renomeado!' : (d.error || 'Erro ao renomear'));
                                    loadFiles();
                                  },
                                });
                              }}>Renomear</button>
                              <button className="om-btn danger" onClick={() => setConfirmModal({
                                title: 'Apagar Arquivo / Pasta',
                                msg: `Tem certeza que deseja apagar ${full}?`,
                                onConfirm: async () => {
                                  const r = await fetch('/api/files/delete?path=' + encodeURIComponent(full), { method: 'POST' });
                                  const d = await r.json();
                                  showToast(d.ok ? 'Removido' : d.error || 'Erro');
                                  loadFiles();
                                },
                              })}>Apagar</button>
                            </td>
                          </tr>
                        );
                      })}
                    </tbody>
                  </table>
                </div>
              </div>
            )}

            {tab === 'pkg' && (
              <div className="om-card">
                <div className="om-card-head">
                  <span className="om-card-label">Instalador &amp; Fila de PKG (/data, /data/pkg, USB)</span>
                  <div style={{ display: 'flex', gap: 8 }}>
                    <button className="om-btn" onClick={fetchLibrary}>Atualizar Lista</button>
                    <label className="om-btn primary">
                      Enviar &amp; Instalar .PKG <input type="file" accept=".pkg" style={{ display: 'none' }} onChange={uploadAndInstallPkg} />
                    </label>
                  </div>
                </div>
                <div style={{ display: 'flex', gap: 8, alignItems: 'center', flexWrap: 'wrap', marginBottom: 12 }}>
                  <span style={{ fontSize: 12, color: 'var(--muted)' }}>Ao terminar a fila:</span>
                  <button className={`om-btn ${postAction === 'none' ? 'primary' : ''}`} onClick={() => { setPostAction('none'); fetch('/api/pkg/post?action=none', { method: 'POST' }); }}>Nada</button>
                  <button className={`om-btn ${postAction === 'buzzer' ? 'primary' : ''}`} onClick={() => { setPostAction('buzzer'); fetch('/api/pkg/post?action=buzzer', { method: 'POST' }); }}>Tocar Bip</button>
                  <span style={{ marginLeft: 'auto', display: 'flex', alignItems: 'center', gap: 8 }}>
                    <button
                      className={`om-btn ${status?.pkg_job?.auto_delete ? 'primary' : ''}`}
                      onClick={async () => {
                        const next = status?.pkg_job?.auto_delete ? 0 : 1;
                        await fetch(`/api/pkg/autodelete?enabled=${next}`, { method: 'POST' });
                        showToast(next ? 'Auto-apagar .pkg ativado (/data)' : 'Auto-apagar .pkg desativado');
                        fetchStatus();
                      }}
                    >
                      Auto-apagar .pkg após instalar: {status?.pkg_job?.auto_delete ? 'ON' : 'OFF'}
                    </button>
                  </span>
                </div>
                {status?.pkg_job && status.pkg_job.state !== 'idle' && (
                  <div style={{ padding: '10px 12px', marginBottom: 12, borderRadius: 8, background: 'var(--panel-2)', border: '1px solid var(--border)', fontSize: 12.5 }}>
                    <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 8 }}>
                      <span><strong>Status PKG:</strong> {status.pkg_job.state === 'installing' ? 'Instalando...' : status.pkg_job.state === 'done' ? 'Concluído' : `Erro (${status.pkg_job.code})`} — <span className="mono">{status.pkg_job.path}</span></span>
                      {(status.pkg_job.queue || []).length > 0 && (
                        <button className="om-btn danger" style={{ padding: '3px 9px', fontSize: 11.5 }} onClick={async () => {
                          await fetch('/api/pkg/queue/clear', { method: 'POST' });
                          showToast('Fila limpa');
                          fetchStatus();
                        }}>Limpar Fila ({status.pkg_job.queue.length})</button>
                      )}
                    </div>
                    {(status.pkg_job.queue || []).length > 0 && (
                      <div className="mono" style={{ fontSize: 11.5, color: 'var(--muted)', marginTop: 6 }}>
                        Na fila: {status.pkg_job.queue.join(' → ')}
                      </div>
                    )}
                  </div>
                )}
                <form onSubmit={(e) => { e.preventDefault(); if (manualPkgPath) installPkg(manualPkgPath); }} style={{ display: 'flex', gap: 8, marginBottom: 14 }}>
                  <input className="om-input mono" value={manualPkgPath} onChange={(e) => setManualPkgPath(e.target.value)} placeholder="/data/jogo.pkg ou /mnt/usb0/jogo.pkg" style={{ flex: 1 }} />
                  <button type="submit" className="om-btn">Enfileirar Caminho</button>
                </form>
                {pkgs.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhum arquivo .pkg encontrado em /data ou USB</div> : (
                  <div className="om-table-wrap">
                    <table className="om-table">
                      <thead><tr><th>Arquivo</th><th>Title ID</th><th>Content ID</th><th>Tamanho</th><th>Ação</th></tr></thead>
                      <tbody>
                        {pkgs.map((p, i) => (
                          <tr key={i}>
                            <td className="mono">{p.name}</td>
                            <td><span className="om-pill blue mono">{p.title_id}</span></td>
                            <td className="mono" style={{ fontSize: 11.5, color: 'var(--muted)' }}>{p.content_id}</td>
                            <td className="mono">{fmtSize(p.size)}</td>
                            <td><button className="om-btn primary" onClick={() => installPkg(p.path)}>Instalar</button></td>
                          </tr>
                        ))}
                      </tbody>
                    </table>
                  </div>
                )}
              </div>
            )}

            {tab === 'payloads' && (
              <>
                <div className="om-card" style={{ marginBottom: 16 }}>
                  <div className="om-card-head"><span className="om-card-label">Payloads Locais (/data/payloads → elfldr :9021)</span></div>
                  {(status?.payloads || []).length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhum .elf ou .bin encontrado</div> : (
                    <div className="om-table-wrap">
                      <table className="om-table">
                        <thead><tr><th>Payload</th><th>Tamanho</th><th>Ação</th></tr></thead>
                        <tbody>
                          {status.payloads.map((p, i) => (
                            <tr key={i}>
                              <td className="mono">{p.name}</td><td className="mono">{fmtSize(p.size)}</td>
                              <td><button className="om-btn primary" onClick={() => runPayload(p.name)}>Executar</button></td>
                            </tr>
                          ))}
                        </tbody>
                      </table>
                    </div>
                  )}
                </div>

                <div className="om-card">
                  <div className="om-card-head">
                    <span className="om-card-label">Plugins GoldHEN (/data/GoldHEN/plugins.ini)</span>
                    <button className="om-btn" onClick={fetchLibrary}>Atualizar</button>
                  </div>
                  {plugins.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhum plugin .prx encontrado em /data/GoldHEN/plugins</div> : (
                    <div className="om-table-wrap">
                      <table className="om-table">
                        <thead><tr><th>Plugin (.prx)</th><th>Status</th><th>Ação</th></tr></thead>
                        <tbody>
                          {plugins.map((pl, i) => (
                            <tr key={i}>
                              <td className="mono">{pl.name}</td>
                              <td><span className={`om-pill ${pl.enabled ? 'ok' : ''}`}>{pl.enabled ? 'Ativo' : 'Inativo'}</span></td>
                              <td>
                                <button
                                  className={`om-btn ${pl.enabled ? 'danger' : 'primary'}`}
                                  onClick={async () => {
                                    const next = pl.enabled ? 0 : 1;
                                    const r = await fetch(`/api/plugins/toggle?name=${encodeURIComponent(pl.name)}&enabled=${next}`, { method: 'POST' });
                                    const d = await r.json();
                                    showToast(d.ok ? `${pl.name} ${next ? 'ativado' : 'desativado'}` : (d.error || 'Erro'));
                                    fetchLibrary();
                                  }}
                                >
                                  {pl.enabled ? 'Desativar' : 'Ativar'}
                                </button>
                              </td>
                            </tr>
                          ))}
                        </tbody>
                      </table>
                    </div>
                  )}
                </div>
              </>
            )}

            {tab === 'autoloader' && (
              <div className="om-card">
                <div className="om-card-head">
                  <span className="om-card-label">Autoloader (/data/orbismgr/autoload.txt)</span>
                  <button className="om-btn primary" onClick={async () => {
                    const r = await fetch('/api/autoload/run', { method: 'POST' });
                    const d = await r.json();
                    showToast(`Autoloader executou ${d.ran || 0} payload(s)`);
                  }}>Executar Sequência</button>
                </div>
                <div className="om-grid-eq">
                  <div>
                    <div className="om-kpi-top" style={{ marginBottom: 8 }}>Disponíveis</div>
                    {(status?.payloads || []).map((p, i) => (
                      <div key={i} style={{ display: 'flex', justifyContent: 'space-between', padding: '8px 0', borderBottom: '1px solid var(--border)' }}>
                        <span className="mono">{p.name}</span>
                        <button className="om-btn" onClick={() => saveAutoload([...autoloadSeq, p.name])}>+ Adicionar</button>
                      </div>
                    ))}
                  </div>
                  <div>
                    <div className="om-kpi-top" style={{ marginBottom: 8 }}>Fila de Boot ({autoloadSeq.length})</div>
                    {autoloadSeq.map((name, i) => (
                      <div key={i} style={{ display: 'flex', justifyContent: 'space-between', padding: '8px 0', borderBottom: '1px solid var(--border)' }}>
                        <span className="mono">{i + 1}. {name}</span>
                        <button className="om-btn danger" onClick={() => saveAutoload(autoloadSeq.filter((_, idx) => idx !== i))}>Remover</button>
                      </div>
                    ))}
                  </div>
                </div>
              </div>
            )}

            {tab === 'saves' && (
              <div className="om-card">
                <div className="om-card-head">
                  <span className="om-card-label">Save Data (/user/home/*/savedata)</span>
                  <button
                    className={`om-btn ${status?.auto_backup_saves ? 'primary' : ''}`}
                    onClick={async () => {
                      const next = status?.auto_backup_saves ? 0 : 1;
                      await fetch(`/api/saves/autobackup?enabled=${next}`, { method: 'POST' });
                      showToast(next ? 'Backup automático ao fechar jogo: ON' : 'Backup automático: OFF');
                      fetchStatus();
                    }}
                  >
                    Backup automático ao fechar jogo: {status?.auto_backup_saves ? 'ON' : 'OFF'}
                  </button>
                </div>
                {lib.saves.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhum save encontrado</div> : (
                  <div className="om-table-wrap">
                    <table className="om-table">
                      <thead><tr><th>Usuário</th><th>Jogo</th><th>TitleID</th><th>Ação</th></tr></thead>
                      <tbody>
                        {lib.saves.map((s, i) => (
                          <tr key={i}>
                            <td><strong>{s.user_name || s.user}</strong> <span style={{ color: 'var(--muted)' }} className="mono">({s.user})</span></td>
                            <td>{s.title || s.title_id}</td>
                            <td><span className="om-pill blue mono">{s.title_id}</span></td>
                            <td style={{ display: 'flex', gap: 6 }}>
                              <button className="om-btn" onClick={() => { setTab('files'); loadFiles(s.path); }}>Abrir Pasta</button>
                              <a className="om-btn primary" href={'/api/files/zip?path=' + encodeURIComponent(s.path)}>Baixar .zip</a>
                            </td>
                          </tr>
                        ))}
                      </tbody>
                    </table>
                  </div>
                )}
              </div>
            )}

            {tab === 'media' && (
              <div className="om-card">
                <div className="om-card-head"><span className="om-card-label">Capturas &amp; Clipes (/user/av_contents)</span></div>
                {lib.media.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhuma mídia encontrada</div> : (
                  <div className="om-table-wrap">
                    <table className="om-table">
                      <thead><tr><th>Arquivo</th><th>Tipo</th><th>Tamanho</th><th>Ações</th></tr></thead>
                      <tbody>
                        {lib.media.map((m, i) => (
                          <tr key={i}>
                            <td className="mono">{m.name}</td><td>{m.type}</td><td className="mono">{fmtSize(m.size)}</td>
                            <td style={{ display: 'flex', gap: 6 }}>
                              <button className="om-btn" onClick={() => openPreview(m.path, m.name, m.size)}>Ver</button>
                              <a className="om-btn" href={'/api/files/download?path=' + encodeURIComponent(m.path)}>Baixar</a>
                            </td>
                          </tr>
                        ))}
                      </tbody>
                    </table>
                  </div>
                )}
              </div>
            )}

            {tab === 'processes' && (
              <div className="om-card">
                <div className="om-card-head">
                  <span className="om-card-label">Processos em Execução (Top RAM)</span>
                  {status?.memory && (
                    <span className="om-pill blue mono">
                      RAM Processos: {status.memory.used_mb.toFixed(0)} / {status.memory.total_mb} MiB ({status.memory.used_pct.toFixed(1)}%)
                    </span>
                  )}
                </div>
                {status?.memory && (
                  <div className="om-bar" style={{ marginBottom: 14 }}>
                    <div className="om-bar-fill" style={{ width: `${Math.min(100, status.memory.used_pct)}%` }} />
                  </div>
                )}
                <div className="om-table-wrap">
                  <table className="om-table">
                    <thead><tr><th>PID</th><th>Nome</th><th>TitleID</th><th>RAM</th></tr></thead>
                    <tbody>
                      {(status?.processes || []).map((p, i) => (
                        <tr key={i}><td className="mono">{p.pid}</td><td className="mono">{p.name}</td><td className="mono">{p.title_id}</td><td className="mono">{p.mem_mb.toFixed(1)} MiB</td></tr>
                      ))}
                    </tbody>
                  </table>
                </div>
              </div>
            )}

            {tab === 'logs' && (
              <div className="om-grid-eq">
                <div className="om-card">
                  <div className="om-card-head"><span className="om-card-label">Logs do Orbis Manager ({lib.logs.length})</span></div>
                  <div className="om-table-wrap">
                    <table className="om-table">
                      <thead><tr><th>Nível</th><th>Mensagem</th></tr></thead>
                      <tbody>
                        {[...lib.logs].reverse().map((l, i) => (
                          <tr key={i}><td><span className="om-pill blue">{l.level}</span></td><td className="mono">{l.msg}</td></tr>
                        ))}
                      </tbody>
                    </table>
                  </div>
                </div>
                <div className="om-card">
                  <div className="om-card-head">
                    <span className="om-card-label">Kernel Log (/dev/klog)</span>
                    <button className="om-btn" onClick={fetchKlog}>Ler klog</button>
                  </div>
                  <pre className="mono" style={{ whiteSpace: 'pre-wrap', fontSize: 12, background: 'var(--panel-2)', padding: 12, borderRadius: 8, border: '1px solid var(--border)', maxHeight: 360, overflow: 'auto', margin: 0 }}>
                    {klogText || 'Clique em "Ler klog" para consultar o buffer do kernel.'}
                  </pre>
                </div>
              </div>
            )}

            {tab === 'settings' && (
              <>
                <div className="om-grid-eq">
                  <div className="om-card">
                    <div className="om-card-head"><span className="om-card-label">Controle Térmico (PS4 Slim)</span></div>
                    <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', marginBottom: 14 }}>
                      <button className={`om-btn ${status?.fan?.mode === 'stock' ? 'primary' : ''}`} onClick={() => { setManualTemp(79); setFan('mode=stock'); }}>Padrão Sony (79°C)</button>
                      <button className={`om-btn ${status?.fan?.mode === 'silent' ? 'primary' : ''}`} onClick={() => { setManualTemp(76); setFan('mode=silent'); }}>Silencioso (76°C)</button>
                      <button className={`om-btn ${status?.fan?.mode === 'balanced' ? 'primary' : ''}`} onClick={() => { setManualTemp(70); setFan('mode=balanced'); }}>Balanceado (70°C)</button>
                      <button className={`om-btn ${status?.fan?.mode === 'cool' ? 'primary' : ''}`} onClick={() => { setManualTemp(62); setFan('mode=cool'); }}>Frio (62°C)</button>
                    </div>
                    <div className="om-kpi-top">Alvo manual: {manualTemp} °C</div>
                    <div style={{ display: 'flex', gap: 10, alignItems: 'center', margin: '8px 0 14px' }}>
                      <input type="range" min="55" max="82" value={manualTemp} onChange={(e) => setManualTemp(Number(e.target.value))}
                        onPointerUp={() => setFan(`mode=manual&target=${manualTemp}`)} style={{ flex: 1 }} />
                      <button className="om-btn primary" onClick={() => setFan(`mode=manual&target=${manualTemp}`)}>Aplicar</button>
                    </div>
                    <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
                      <span style={{ fontSize: 12, color: 'var(--muted)' }}>Alerta acima de:</span>
                      <input className="om-input mono" type="number" min="60" max="85" value={alertTemp} onChange={(e) => setAlertTemp(Number(e.target.value))} style={{ width: 76 }} />
                      <button className="om-btn" onClick={() => setFan(`alert=${alertTemp}`)}>Salvar</button>
                    </div>
                  </div>

                  <div className="om-card">
                    <div className="om-card-head"><span className="om-card-label">Aparência &amp; Hardware</span></div>
                    <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', marginBottom: 14 }}>
                      <button className={`om-btn ${theme === 'light' ? 'primary' : ''}`} onClick={() => setTheme('light')}>Claro</button>
                      <button className={`om-btn ${theme === 'dark' ? 'primary' : ''}`} onClick={() => setTheme('dark')}>Escuro</button>
                      <button className={`om-btn ${lang === 'pt' ? 'primary' : ''}`} onClick={() => setLang('pt')}>PT-BR</button>
                      <button className={`om-btn ${lang === 'en' ? 'primary' : ''}`} onClick={() => setLang('en')}>EN-US</button>
                    </div>
                    <div style={{ fontSize: 12.5, color: 'var(--muted)', marginBottom: 4 }}>Console: <strong style={{ color: 'var(--text)' }}>PlayStation 4 Slim (OrbisOS)</strong></div>
                    <div style={{ fontSize: 12.5, color: 'var(--muted)' }}>HTTP: <strong className="mono" style={{ color: 'var(--text)' }}>7070</strong> • elfldr: <strong className="mono" style={{ color: 'var(--text)' }}>127.0.0.1:9021</strong></div>
                  </div>
                </div>

                <div className="om-grid-eq">
                  <div className="om-card">
                    <div className="om-card-head"><span className="om-card-label">Perfil de Fan Automático por Jogo</span></div>
                    <form style={{ display: 'flex', gap: 8, flexWrap: 'wrap', marginBottom: 12 }} onSubmit={async (e) => {
                      e.preventDefault();
                      if (!ruleTid.trim()) return;
                      await fetch(`/api/fan/rules?title_id=${encodeURIComponent(ruleTid.trim().toUpperCase())}&mode=${ruleMode}`, { method: 'POST' });
                      setRuleTid('');
                      showToast('Regra salva');
                      fetchLibrary();
                    }}>
                      <input className="om-input mono" value={ruleTid} onChange={(e) => setRuleTid(e.target.value)} placeholder="TitleID (ex: CUSA00001)" style={{ flex: 1, minWidth: 140 }} />
                      <select className="om-input" value={ruleMode} onChange={(e) => setRuleMode(e.target.value)}>
                        <option value="cool">Frio (62°C)</option>
                        <option value="balanced">Balanceado (70°C)</option>
                        <option value="silent">Silencioso (76°C)</option>
                        <option value="stock">Padrão Sony (79°C)</option>
                      </select>
                      <button type="submit" className="om-btn primary">Salvar Regra</button>
                    </form>
                    {fanRules.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhuma regra cadastrada</div> : (
                      <table className="om-table">
                        <thead><tr><th>TitleID</th><th>Perfil</th><th>Ação</th></tr></thead>
                        <tbody>
                          {fanRules.map((r, i) => (
                            <tr key={i}>
                              <td className="mono">{r.title_id}</td><td><span className="om-pill blue">{r.mode}</span></td>
                              <td><button className="om-btn danger" onClick={async () => {
                                await fetch(`/api/fan/rules?title_id=${encodeURIComponent(r.title_id)}&mode=delete`, { method: 'POST' });
                                fetchLibrary();
                              }}>Remover</button></td>
                            </tr>
                          ))}
                        </tbody>
                      </table>
                    )}
                  </div>

                  <div className="om-card">
                    <div className="om-card-head">
                      <span className="om-card-label">Limpeza Rápida (.tmp / .log / .pkg)</span>
                      <button className="om-btn" onClick={fetchLibrary}>Escanear</button>
                    </div>
                    {cleanupItems.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhum arquivo temporário encontrado</div> : (
                      <table className="om-table">
                        <thead><tr><th>Arquivo</th><th>Tipo</th><th>Tamanho</th><th>Ação</th></tr></thead>
                        <tbody>
                          {cleanupItems.map((c, i) => (
                            <tr key={i}>
                              <td className="mono">{c.name}</td>
                              <td><span className={`om-pill ${c.kind === 'pkg' ? 'blue' : ''}`}>{c.kind === 'pkg' ? 'PKG' : 'TEMP/LOG'}</span></td>
                              <td className="mono">{fmtSize(c.size)}</td>
                              <td><button className="om-btn danger" onClick={() => setConfirmModal({
                                title: 'Limpar Arquivo',
                                msg: `Apagar ${c.path}?`,
                                onConfirm: async () => {
                                  await fetch('/api/files/delete?path=' + encodeURIComponent(c.path), { method: 'POST' });
                                  showToast('Removido');
                                  fetchLibrary();
                                },
                              })}>Apagar</button></td>
                            </tr>
                          ))}
                        </tbody>
                      </table>
                    )}
                  </div>
                </div>
              </>
            )}
          </div>
        </div>
      </div>

      {preview && (
        <div className="om-modal-bg" onClick={() => setPreview(null)}>
          <div className="om-modal" onClick={(e) => e.stopPropagation()}>
            <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', marginBottom: 12 }}>
              <strong className="mono">{preview.name}</strong>
              <button className="om-btn" onClick={() => setPreview(null)}>Fechar</button>
            </div>
            {preview.type === 'image' ? (
              <img src={preview.url} alt={preview.name} style={{ maxWidth: '100%', borderRadius: 8 }} />
            ) : (
              <div>
                <textarea className="om-input mono" value={preview.edited} onChange={(e) => setPreview({ ...preview, edited: e.target.value })}
                  style={{ width: '100%', minHeight: 320, fontSize: 12, marginBottom: 10 }} />
                <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
                  <button className="om-btn primary" onClick={async () => {
                    const r = await fetch('/api/files/save?path=' + encodeURIComponent(preview.path), { method: 'POST', body: preview.edited });
                    const d = await r.json();
                    showToast(d.ok ? 'Arquivo salvo!' : (d.error || 'Erro ao salvar'));
                    if (d.ok) { setPreview(null); loadFiles(); }
                  }}>Salvar Alterações</button>
                </div>
              </div>
            )}
          </div>
        </div>
      )}

      {cmdOpen && (
        <div className="om-modal-bg" onClick={() => setCmdOpen(false)}>
          <div className="om-modal" style={{ maxWidth: 420 }} onClick={(e) => e.stopPropagation()}>
            <input className="om-input" autoFocus placeholder="Ir para tela..." value={cmdFilter} onChange={(e) => setCmdFilter(e.target.value)} style={{ width: '100%', marginBottom: 10 }} />
            {ALL_ITEMS.filter((t) => (t.pt + t.en).toLowerCase().includes(cmdFilter.toLowerCase())).map((t) => (
              <button key={t.id} className="om-nav-item" onClick={() => { setTab(t.id); setCmdOpen(false); setCmdFilter(''); }}>
                <span className="om-nav-left">{ICONS[t.id]}<span>{lang === 'pt' ? t.pt : t.en}</span></span>
              </button>
            ))}
          </div>
        </div>
      )}

      {mkdirOpen && (
        <div className="om-modal-bg" onClick={() => setMkdirOpen(false)}>
          <div className="om-modal" style={{ maxWidth: 420 }} onClick={(e) => e.stopPropagation()}>
            <div className="om-card-head" style={{ marginBottom: 12 }}>
              <span className="om-card-label" style={{ color: 'var(--text)' }}>Nova Pasta</span>
            </div>
            <form onSubmit={async (e) => {
              e.preventDefault();
              const n = mkdirName.trim();
              if (!n) return;
              const r = await fetch('/api/files/mkdir?path=' + encodeURIComponent(joinPath(browsePath, n)), { method: 'POST' });
              const d = await r.json();
              setMkdirOpen(false);
              showToast(d.ok ? 'Pasta criada!' : (d.error || 'Erro ao criar pasta'));
              loadFiles();
            }}>
              <div style={{ fontSize: 12, color: 'var(--muted)', marginBottom: 8 }}>Destino: <strong className="mono">{browsePath}</strong></div>
              <input className="om-input mono" autoFocus placeholder="Nome da nova pasta..." value={mkdirName} onChange={(e) => setMkdirName(e.target.value)} style={{ width: '100%', marginBottom: 14 }} />
              <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
                <button type="button" className="om-btn" onClick={() => setMkdirOpen(false)}>Cancelar</button>
                <button type="submit" className="om-btn primary">Criar Pasta</button>
              </div>
            </form>
          </div>
        </div>
      )}

      {confirmModal && (
        <div className="om-modal-bg" onClick={() => setConfirmModal(null)}>
          <div className="om-modal" style={{ maxWidth: 420 }} onClick={(e) => e.stopPropagation()}>
            <div className="om-card-head" style={{ marginBottom: 10 }}>
              <span className="om-card-label" style={{ color: 'var(--text)' }}>{confirmModal.title}</span>
            </div>
            <div style={{ fontSize: 13, color: 'var(--muted)', marginBottom: 16 }}>{confirmModal.msg}</div>
            <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
              <button className="om-btn" onClick={() => setConfirmModal(null)}>Cancelar</button>
              <button className="om-btn danger" onClick={() => { const fn = confirmModal.onConfirm; setConfirmModal(null); fn(); }}>Confirmar</button>
            </div>
          </div>
        </div>
      )}

      {promptModal && (
        <div className="om-modal-bg" onClick={() => setPromptModal(null)}>
          <div className="om-modal" style={{ maxWidth: 460 }} onClick={(e) => e.stopPropagation()}>
            <div className="om-card-head" style={{ marginBottom: 10 }}>
              <span className="om-card-label" style={{ color: 'var(--text)' }}>{promptModal.title}</span>
            </div>
            <form onSubmit={(e) => {
              e.preventDefault();
              const val = promptVal.trim();
              if (!val) return;
              const fn = promptModal.onSubmit;
              setPromptModal(null);
              fn(val);
            }}>
              <div style={{ fontSize: 12, color: 'var(--muted)', marginBottom: 8 }}>{promptModal.label}</div>
              <input className="om-input mono" autoFocus value={promptVal} onChange={(e) => setPromptVal(e.target.value)} style={{ width: '100%', marginBottom: 14 }} />
              <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
                <button type="button" className="om-btn" onClick={() => setPromptModal(null)}>Cancelar</button>
                <button type="submit" className="om-btn primary">{promptModal.btn}</button>
              </div>
            </form>
          </div>
        </div>
      )}

      {qrOpen && (
        <div className="om-modal-bg" onClick={() => setQrOpen(false)}>
          <div className="om-modal" style={{ maxWidth: 320, textAlign: 'center' }} onClick={(e) => e.stopPropagation()}>
            <div className="om-card-head" style={{ marginBottom: 10 }}>
              <span className="om-card-label" style={{ color: 'var(--text)' }}>Abrir no Celular</span>
            </div>
            <div style={{ background: '#fff', padding: 12, borderRadius: 10, display: 'inline-block', marginBottom: 10 }}
              dangerouslySetInnerHTML={{ __html: qrSvg }} />
            <div className="mono" style={{ fontSize: 12, color: 'var(--muted)', marginBottom: 12 }}>
              {status ? `http://${status.ip}:${status.port}` : window.location.origin}
            </div>
            <button className="om-btn" onClick={() => setQrOpen(false)}>Fechar</button>
          </div>
        </div>
      )}

      {toastMsg && <div className="om-toast">{toastMsg}</div>}
    </div>
  );
}
