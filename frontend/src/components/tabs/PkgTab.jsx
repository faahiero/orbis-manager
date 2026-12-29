import { useMemo, useState } from 'react';
import { fmtSize } from '../../utils/format';

function inferPkgKind(name) {
  const n = (name || '').toLowerCase();
  if (/update|patch/.test(n)) return { label: 'UPDATE', cls: 'warn' };
  if (/\bdlc\b|[-_]dlc[-_.]|addon|add-on/.test(n)) return { label: 'DLC', cls: 'blue' };
  if (/\bfix\b|[-_]fix[-_.]|backport/.test(n)) return { label: 'FIX', cls: 'err' };
  if (/game|base|full/.test(n)) return { label: 'BASE', cls: 'ok' };
  return null;
}

function inferTitleId(name) {
  const m = String(name || '').match(/\b(CUSA|LAPY|NPXX|NPXS|PCAS|PCSA|CUSB|PLAS)\d{5}\b/i)
    || String(name || '').match(/[-_](CUSA|LAPY|NPXX|NPXS|PCAS|PCSA|CUSB|PLAS)(\d{5})[-_.]/i);
  if (!m) return '';
  return (m[2] ? `${m[1]}${m[2]}` : m[0]).toUpperCase();
}

function baseName(p) {
  if (!p) return '';
  const idx = p.lastIndexOf('/');
  return idx >= 0 ? p.slice(idx + 1) : p;
}

function isUsbPath(p) {
  return typeof p === 'string' && p.startsWith('/mnt/usb');
}

export function PkgTab({
  pkgs,
  pcPkgs,
  installedApps = [],
  status,
  postAction,
  onRefresh,
  onUploadAndInstall,
  onPostActionChange,
  autoInstallUpload = true,
  onAutoInstallToggle,
  onAutoDeleteToggle,
  onInstallPkg,
  onInstallPcPkg,
  onDeletePkg,
  onClearQueue,
  onClearPcQueue,
}) {
  const [filter, setFilter] = useState('all');

  const pkgJob = status?.pkg_job || null;
  const pcPull = pkgJob?.pc_pull || null;
  const pcPulling = pcPull?.state === 'downloading';
  const pcQueue = Array.isArray(pcPull?.queue) ? pcPull.queue : [];
  const instQueue = Array.isArray(pkgJob?.queue) ? pkgJob.queue : [];
  const installing = pkgJob?.state === 'installing';

  const { rows, counts } = useMemo(() => {
    const pcFiles = (pcPkgs?.files || []).filter((f) => {
      const n = (f?.name || '').toLowerCase();
      return n.endsWith('.pkg') || n.endsWith('.fpkg');
    });

    const pcKeySet = new Set(pcFiles.map((f) => `${(f.name || '').toLowerCase()}:${Number(f.size || 0)}`));
    const merged = [];
    const matchedPcKeys = new Set();

    for (const p of pkgs || []) {
      const origin = isUsbPath(p.path) ? 'usb' : 'ps4';
      const key = `${(p.name || '').toLowerCase()}:${Number(p.size || 0)}`;
      const alsoOnPc = pcKeySet.has(key);
      if (alsoOnPc) matchedPcKeys.add(key);
      merged.push({
        id: `${origin}:${p.path || p.name}`,
        origin,
        name: p.name || baseName(p.path),
        path: p.path || '',
        titleId: p.title_id && p.title_id !== '-' ? p.title_id : '',
        contentId: p.content_id && p.content_id !== 'Desconhecido' ? p.content_id : '',
        size: Number(p.size || 0),
        alsoOnPc,
      });
    }

    for (const f of pcFiles) {
      const key = `${(f.name || '').toLowerCase()}:${Number(f.size || 0)}`;
      if (matchedPcKeys.has(key)) continue;
      merged.push({
        id: `pc:${f.name}`,
        origin: 'pc',
        name: f.name,
        path: '',
        titleId: '',
        contentId: '',
        size: Number(f.size || 0),
        alsoOnPc: false,
      });
    }

    const order = { ps4: 0, usb: 1, pc: 2 };
    merged.sort((a, b) => {
      if (order[a.origin] !== order[b.origin]) return order[a.origin] - order[b.origin];
      return a.name.localeCompare(b.name, 'pt-BR', { sensitivity: 'base' });
    });

    const c = { all: merged.length, pc: 0, ps4: 0, usb: 0 };
    for (const r of merged) c[r.origin]++;
    return { rows: merged, counts: c };
  }, [pkgs, pcPkgs]);

  const filteredRows = useMemo(() => {
    if (filter === 'all') return rows;
    return rows.filter((r) => r.origin === filter);
  }, [rows, filter]);

  const pcQueueNames = useMemo(() => new Set(pcQueue.map((q) => (typeof q === 'string' ? q : q.name))), [pcQueue]);
  const instQueuePaths = useMemo(() => new Set(instQueue), [instQueue]);
  const instQueueNames = useMemo(() => new Set(instQueue.map(baseName)), [instQueue]);
  const installedMap = useMemo(() => {
    const map = new Map();
    for (const app of installedApps || []) {
      const tid = (app?.title_id || '').toUpperCase();
      if (tid) map.set(tid, app);
    }
    return map;
  }, [installedApps]);

  const hasActivity =
    (pcPull && pcPull.state !== 'idle') ||
    pcQueue.length > 0 ||
    (pkgJob && pkgJob.state !== 'idle') ||
    instQueue.length > 0;

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 14 }}>
      <div className="om-card">
        <div className="om-card-head">
          <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
            <span className="om-card-label">Biblioteca &amp; Instalação de PKGs</span>
            {pcPkgs?.ok ? (
              <span className="om-pill ok mono">PC {pcPkgs.host}:{pcPkgs.port}</span>
            ) : (
              <span className="om-pill err">
                {pcPkgs?.host ? `PC Offline (${pcPkgs.host}:${pcPkgs.port})` : 'PC não configurado'}
              </span>
            )}
          </div>
          <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
            <button type="button" className="om-btn" onClick={onRefresh}>Atualizar</button>
            <label
              className="om-btn primary"
              title={
                autoInstallUpload
                  ? 'Enviar um arquivo .pkg/.fpkg do navegador para /data/pkg e instalar automaticamente'
                  : 'Enviar um arquivo .pkg/.fpkg do navegador para /data/pkg (sem instalar automaticamente)'
              }
            >
              Enviar .PKG do PC <input type="file" accept=".pkg,.fpkg" className="sr-only" onChange={onUploadAndInstall} />
            </label>
          </div>
        </div>

        {/* Filter & preferences bar */}
        <div style={{ display: 'flex', gap: 8, alignItems: 'center', justifyContent: 'space-between', flexWrap: 'wrap', marginBottom: 12 }}>
          <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap' }}>
            {[
              { id: 'all', label: `Todos (${counts.all})` },
              { id: 'pc', label: `No PC (${counts.pc})` },
              { id: 'ps4', label: `No PS4 (${counts.ps4})` },
              { id: 'usb', label: `USB (${counts.usb})` },
            ].map((item) => (
              <button
                key={item.id}
                type="button"
                className={`om-btn ${filter === item.id ? 'primary' : ''}`}
                style={{ padding: '5px 10px', fontSize: 12 }}
                onClick={() => setFilter(item.id)}
              >
                {item.label}
              </button>
            ))}
          </div>

          <div style={{ display: 'flex', gap: 6, alignItems: 'center', flexWrap: 'wrap' }}>
            <button
              type="button"
              className={`om-btn ${postAction === 'buzzer' ? 'primary' : ''}`}
              style={{ padding: '5px 10px', fontSize: 12 }}
              onClick={() => onPostActionChange(postAction === 'buzzer' ? 'none' : 'buzzer')}
              title="Tocar bip no PS4 ao concluir toda a fila de instalação"
            >
              Bip ao fim: {postAction === 'buzzer' ? 'ON' : 'OFF'}
            </button>
            <button
              type="button"
              className={`om-btn ${autoInstallUpload ? 'primary' : ''}`}
              style={{ padding: '5px 10px', fontSize: 12 }}
              onClick={onAutoInstallToggle}
              title="Iniciar instalação automaticamente após concluir o upload pelo botão Enviar .PKG do PC"
            >
              Auto-instalar: {autoInstallUpload ? 'ON' : 'OFF'}
            </button>
            <button
              type="button"
              className={`om-btn ${pkgJob?.auto_delete ? 'primary' : ''}`}
              style={{ padding: '5px 10px', fontSize: 12 }}
              onClick={onAutoDeleteToggle}
              title="Apagar automaticamente o .pkg em /data ou /data/pkg após instalar com sucesso"
            >
              Auto-apagar: {pkgJob?.auto_delete ? 'ON' : 'OFF'}
            </button>
          </div>
        </div>

        {/* Unified Activity & Queue Panel */}
        {hasActivity && (
          <div style={{ display: 'flex', flexDirection: 'column', gap: 8, padding: '10px 12px', marginBottom: 12, borderRadius: 8, background: 'var(--panel-2)', border: '1px solid var(--border)', fontSize: 12.5 }}>
            {((pcPull && pcPull.state !== 'idle') || pcQueue.length > 0) && (
              <div>
                <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 8, flexWrap: 'wrap', marginBottom: pcPulling ? 6 : 0 }}>
                  <span>
                    <strong>PC → /data/pkg:</strong>{' '}
                    {pcPulling
                      ? `Copiando (${pcPull.percent || 0}%)${pcPull.auto_install ? ' · instalar ao concluir' : ''}`
                      : pcPull?.state === 'done'
                        ? 'Cópia concluída'
                        : pcPull?.state === 'error'
                          ? `Erro: ${pcPull.error || 'falha na transferência'}`
                          : 'Aguardando'}{' '}
                    {pcPull?.name && <span className="mono">— {pcPull.name}</span>}
                  </span>
                  <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
                    {pcPull?.total > 0 && (
                      <span className="mono" style={{ fontSize: 11.5, color: 'var(--muted)' }}>
                        {fmtSize(pcPull.downloaded || 0)} / {fmtSize(pcPull.total)}
                      </span>
                    )}
                    {pcQueue.length > 0 ? (
                      <button type="button" className="om-btn danger" style={{ padding: '2px 8px', fontSize: 11 }} onClick={onClearPcQueue}>
                        Limpar fila PC ({pcQueue.length})
                      </button>
                    ) : (!pcPulling && (pcPull?.state === 'done' || pcPull?.state === 'error')) && (
                      <button type="button" className="om-btn" style={{ padding: '2px 8px', fontSize: 11 }} onClick={onClearPcQueue} title="Dispensar este aviso">
                        × Limpar
                      </button>
                    )}
                  </div>
                </div>
                {pcPulling && (
                  <div style={{ width: '100%', height: 6, borderRadius: 999, background: 'var(--cell-off)', overflow: 'hidden' }}>
                    <div style={{ width: `${Math.min(100, Math.max(0, pcPull.percent || 0))}%`, height: '100%', background: 'var(--blue)', transition: 'width 0.3s ease' }} />
                  </div>
                )}
                {pcQueue.length > 0 && (
                  <div className="mono" style={{ fontSize: 11.5, color: 'var(--muted)', marginTop: 4 }}>
                    Na fila de cópia: {pcQueue.map((q) => (typeof q === 'string' ? q : `${q.name}${q.auto_install ? ' (+instalar)' : ''}`)).join(' → ')}
                  </div>
                )}
              </div>
            )}

            {((pkgJob && pkgJob.state !== 'idle') || instQueue.length > 0) && (
              <div style={{ borderTop: ((pcPull && pcPull.state !== 'idle') || pcQueue.length > 0) ? '1px solid var(--border)' : 'none', paddingTop: ((pcPull && pcPull.state !== 'idle') || pcQueue.length > 0) ? 8 : 0 }}>
                <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 8, flexWrap: 'wrap', marginBottom: installing && pkgJob?.total > 0 ? 6 : 0 }}>
                  <span>
                    <strong>Instalação PS4:</strong>{' '}
                    {installing
                      ? (pkgJob?.total > 0 ? `Instalando (${pkgJob.percent || 0}%)` : 'Instalando...')
                      : pkgJob?.state === 'done'
                        ? 'Concluído'
                        : pkgJob?.state === 'error'
                          ? `Erro (${pkgJob.code})`
                          : 'Aguardando'}{' '}
                    {pkgJob?.path && <span className="mono">— {baseName(pkgJob.path)}</span>}
                  </span>
                  <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
                    {pkgJob?.total > 0 && (
                      <span className="mono" style={{ fontSize: 11.5, color: 'var(--muted)' }}>
                        {fmtSize(pkgJob.downloaded || 0)} / {fmtSize(pkgJob.total)}
                      </span>
                    )}
                    {instQueue.length > 0 ? (
                      <button type="button" className="om-btn danger" style={{ padding: '2px 8px', fontSize: 11 }} onClick={onClearQueue}>
                        Limpar fila ({instQueue.length})
                      </button>
                    ) : (!installing && (pkgJob?.state === 'done' || pkgJob?.state === 'error')) && (
                      <button type="button" className="om-btn" style={{ padding: '2px 8px', fontSize: 11 }} onClick={onClearQueue} title="Dispensar este aviso">
                        × Limpar
                      </button>
                    )}
                  </div>
                </div>
                {installing && pkgJob?.total > 0 && (
                  <div style={{ width: '100%', height: 6, borderRadius: 999, background: 'var(--cell-off)', overflow: 'hidden' }}>
                    <div style={{ width: `${Math.min(100, Math.max(0, pkgJob.percent || 0))}%`, height: '100%', background: 'var(--ok)', transition: 'width 0.3s ease' }} />
                  </div>
                )}
                {instQueue.length > 0 && (
                  <div className="mono" style={{ fontSize: 11.5, color: 'var(--muted)', marginTop: 4 }}>
                    Na fila de instalação: {instQueue.map(baseName).join(' → ')}
                  </div>
                )}
              </div>
            )}
          </div>
        )}

        {!pcPkgs?.ok && filter === 'pc' && (
          <div style={{ padding: '12px 0', color: 'var(--muted)', fontSize: 13 }}>
            {pcPkgs?.error || 'Abra o SuperPSX Downloader no PC e libere a porta 8000 para listar seus jogos baixados aqui.'}
          </div>
        )}

        {filteredRows.length === 0 ? (
          <div style={{ padding: '14px 0', color: 'var(--muted)', fontSize: 13 }}>
            {filter === 'pc'
              ? (pcPkgs?.ok ? 'Todos os .pkg do PC já estão no PS4 ou a pasta downloads está vazia.' : 'SuperPSX offline.')
              : filter === 'ps4'
                ? 'Nenhum arquivo .pkg/.fpkg encontrado em /data ou /data/pkg.'
                : filter === 'usb'
                  ? 'Nenhum arquivo .pkg/.fpkg encontrado em dispositivos USB.'
                  : 'Nenhum arquivo .pkg/.fpkg encontrado no PC, no PS4 ou no USB.'}
          </div>
        ) : (
          <div className="om-table-wrap">
            <table className="om-table">
              <thead>
                <tr>
                  <th>Arquivo</th>
                  <th>Origem</th>
                  <th>Title ID</th>
                  <th>Tamanho</th>
                  <th style={{ textAlign: 'right' }}>Ações</th>
                </tr>
              </thead>
              <tbody>
                {filteredRows.map((row) => {
                  const kind = inferPkgKind(row.name);
                  const inferredTid = !row.titleId ? inferTitleId(row.name) : '';
                  const effectiveTid = row.titleId || inferredTid;
                  const installedApp = effectiveTid ? installedMap.get(effectiveTid.toUpperCase()) : null;
                  const isPatchOrAddon = Boolean(kind && (kind.label === 'UPDATE' || kind.label === 'DLC' || kind.label === 'FIX'));
                  const isBaseInstalled = Boolean(installedApp && !isPatchOrAddon);
                  const installedVer = installedApp?.version ? ` v${installedApp.version}` : '';
                  const isCopying = row.origin === 'pc' && pcPulling && pcPull?.name === row.name;
                  const isPcQueued = row.origin === 'pc' && pcQueueNames.has(row.name);
                  const isInstalling = row.origin !== 'pc' && installing && (pkgJob?.path === row.path || baseName(pkgJob?.path) === row.name);
                  const isInstQueued = row.origin !== 'pc' && (instQueuePaths.has(row.path) || instQueueNames.has(row.name));

                  return (
                    <tr key={row.id}>
                      <td>
                        <div style={{ display: 'flex', flexDirection: 'column', gap: 3 }}>
                          <span className="mono" style={{ wordBreak: 'break-word' }}>{row.name}</span>
                          <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap', alignItems: 'center' }}>
                            {kind && (
                              <span className={`om-pill ${kind.cls}`} style={{ fontSize: 10, padding: '1px 6px' }}>
                                {kind.label}
                              </span>
                            )}
                            {isBaseInstalled && (
                              <span
                                className="om-pill ok"
                                style={{ fontSize: 10, padding: '1px 6px' }}
                                title={installedApp?.title ? `${installedApp.title}${installedVer}` : 'Já instalado no console'}
                              >
                                Instalado{installedVer}
                              </span>
                            )}
                            {!isBaseInstalled && installedApp && isPatchOrAddon && (
                              <span style={{ fontSize: 11, color: 'var(--muted)' }} title={installedApp?.title || ''}>
                                Base instalada{installedVer}
                              </span>
                            )}
                            {row.alsoOnPc && (
                              <span style={{ fontSize: 11, color: 'var(--muted)' }}>também no PC</span>
                            )}
                            {row.contentId && (
                              <span className="mono" style={{ fontSize: 11, color: 'var(--muted)' }}>{row.contentId}</span>
                            )}
                          </div>
                        </div>
                      </td>
                      <td>
                        {row.origin === 'ps4' && <span className="om-pill ok">PS4</span>}
                        {row.origin === 'usb' && <span className="om-pill warn">USB</span>}
                        {row.origin === 'pc' && <span className="om-pill blue">PC</span>}
                      </td>
                      <td>
                        {row.titleId ? (
                          <span className="om-pill blue mono">{row.titleId}</span>
                        ) : inferredTid ? (
                          <span className="om-pill mono" title="Identificado pelo nome do arquivo">{inferredTid}</span>
                        ) : (
                          <span style={{ color: 'var(--muted)' }}>—</span>
                        )}
                      </td>
                      <td className="mono" style={{ whiteSpace: 'nowrap' }}>{fmtSize(row.size)}</td>
                      <td style={{ textAlign: 'right', whiteSpace: 'nowrap' }}>
                        <div style={{ display: 'inline-flex', gap: 8, alignItems: 'center' }}>
                          {row.origin === 'pc' ? (
                            <>
                              <button
                                type="button"
                                className="om-btn"
                                disabled={isCopying || isPcQueued}
                                onClick={() => onInstallPcPkg(row.name, false)}
                                title="Apenas copiar o arquivo para /data/pkg no PS4"
                              >
                                {isCopying ? `${pcPull?.percent || 0}%` : isPcQueued ? 'Na fila' : 'Copiar'}
                              </button>
                              <button
                                type="button"
                                className={`om-btn ${isBaseInstalled ? '' : 'primary'}`}
                                disabled={isCopying || isPcQueued}
                                onClick={() => onInstallPcPkg(row.name, true)}
                                title={isBaseInstalled ? 'Copiar do PC e reinstalar por cima da versão atual' : 'Copiar do PC para /data/pkg e instalar automaticamente'}
                              >
                                {isCopying ? `Copiando (${pcPull?.percent || 0}%)` : isPcQueued ? 'Na fila' : isBaseInstalled ? 'Reinstalar' : 'Instalar'}
                              </button>
                            </>
                          ) : (
                            <>
                              <button
                                type="button"
                                className={`om-btn ${isBaseInstalled ? '' : 'primary'}`}
                                disabled={isInstalling || isInstQueued}
                                onClick={() => onInstallPkg(row.path)}
                                title={isBaseInstalled ? 'Já instalado no PS4 — clique para reinstalar por cima' : 'Instalar este pacote no PS4'}
                              >
                                {isInstalling ? (pkgJob?.total > 0 ? `Instalando (${pkgJob.percent || 0}%)` : 'Instalando...') : isInstQueued ? 'Na fila' : isBaseInstalled ? 'Reinstalar' : 'Instalar'}
                              </button>
                              {row.origin === 'ps4' && (
                                <button
                                  type="button"
                                  className="om-btn danger"
                                  disabled={isInstalling || isInstQueued}
                                  onClick={() => onDeletePkg(row.path, row.name)}
                                  title="Excluir este .pkg do armazenamento do PS4"
                                >
                                  Excluir
                                </button>
                              )}
                            </>
                          )}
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
    </div>
  );
}

export default PkgTab;
