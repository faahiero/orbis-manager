import { MatrixChart } from '../ui/MatrixChart';
import { fmtTime } from '../../utils/format';

export function HomeTab({
  status,
  lib,
  ramHist,
  fanHist,
  diskHist,
  mainDisk,
  diskPct,
  hist,
  minT,
  maxT,
  filteredApps,
  onTabChange,
  onLaunchApp,
  onKillApp,
  onUninstallApp,
  onEjectUsb,
}) {
  return (
    <>
      <div className="om-page-head">
        <div>
          <div style={{ fontSize: 12.5, color: 'var(--muted)' }}>
            PS4 Slim — {status?.active_title && status.active_title !== 'Menu / XMB'
              ? `${status.active_title} em execução`
              : 'Menu / XMB ativo'}
          </div>
          <h1 className="om-page-title">Visão Geral do Servidor</h1>
        </div>
        <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
          <span className="om-btn mono">Sessão {fmtTime(status?.uptime_s || 0)}</span>
          <button className="om-btn primary" onClick={() => onTabChange('pkg')}>+ Instalar PKG</button>
        </div>
      </div>

      <div className="om-kpi-grid">
        <div className="om-card">
          <div className="om-kpi-top">APU Temp</div>
          <div className="om-kpi-mid">
            <div className="om-kpi-val mono">
              {status?.temp_c ?? '--'}<span className="om-kpi-unit">°C</span>
            </div>
            <div className="om-spark">
              {(hist.length ? hist.slice(-6) : [0, 0, 0, 0, 0, 0]).map((v, idx) => (
                <span key={idx} className={v > 0 && idx >= 4 ? 'hi' : ''} style={{ height: `${v > 0 ? Math.max(20, Math.min(100, v)) : 18}%` }} />
              ))}
            </div>
          </div>
          <div className="om-kpi-foot">
            <span>Min {minT}° • Max {maxT}°</span><strong>APU SoC</strong>
          </div>
        </div>

        <div className="om-card">
          <div className="om-kpi-top">Memória RAM</div>
          <div className="om-kpi-mid">
            <div className="om-kpi-val mono">
              {status?.memory ? (status.memory.used_mb / 1024).toFixed(2) : '--'}
              <span className="om-kpi-unit">GB</span>
            </div>
            <div className="om-spark">
              {Array.from({ length: 6 }, (_, idx) => {
                const v = ramHist[ramHist.length - 6 + idx] || 0;
                return <span key={idx} className={v > 0 && idx >= 4 ? 'hi' : ''} style={{ height: `${v > 0 ? Math.max(20, Math.min(100, v)) : 18}%` }} />;
              })}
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
              {Array.from({ length: 6 }, (_, idx) => {
                const v = fanHist[fanHist.length - 6 + idx] || 0;
                return <span key={idx} className={v > 0 && idx >= 4 ? 'hi' : ''} style={{ height: `${v > 0 ? Math.max(20, Math.min(100, v)) : 18}%` }} />;
              })}
            </div>
          </div>
          <div className="om-kpi-foot"><span>Alerta {status?.fan?.alert_temp ?? '--'}°C</span><strong>Modo {status?.fan?.mode || '--'}</strong></div>
        </div>

        <div className="om-card">
          <div className="om-kpi-top">Disco Livre</div>
          <div className="om-kpi-mid">
            <div className="om-kpi-val mono">{mainDisk ? mainDisk.free_gb.toFixed(0) : '--'}<span className="om-kpi-unit">GB</span></div>
            <div className="om-spark">
              {Array.from({ length: 6 }, (_, idx) => {
                const v = diskHist[diskHist.length - 6 + idx] || 0;
                return <span key={idx} className={v > 0 && idx >= 4 ? 'hi' : ''} style={{ height: `${v > 0 ? Math.max(20, Math.min(100, v)) : 18}%` }} />;
              })}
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
              <circle
                cx="18"
                cy="18"
                r="14"
                fill="none"
                stroke="var(--blue)"
                strokeWidth="4"
                strokeDasharray={`${diskPct} ${100 - diskPct}`}
                strokeDashoffset="25"
                strokeLinecap="round"
              />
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
            <button className="om-btn" style={{ padding: '4px 10px', fontSize: 11.5 }} onClick={() => onTabChange('files')}>Gerenciador</button>
          </div>
          {filteredApps.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhum app encontrado</div> : (
            <div className="om-table-wrap">
              <table className="om-table">
                <thead><tr><th>Título</th><th>Title ID</th><th>Versão</th><th>Ações</th></tr></thead>
                <tbody>
                  {filteredApps.map((a) => (
                    <tr key={a.title_id || a.title}>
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
                      <td>
                        <div className="om-cell-actions">
                          <button type="button" className="om-btn" style={{ padding: '3px 8px', fontSize: 11.5 }} onClick={() => onLaunchApp(a.title_id)}>Abrir</button>
                          <button type="button" className="om-btn" style={{ padding: '3px 8px', fontSize: 11.5 }} onClick={() => onKillApp(a.title_id)}>Fechar</button>
                          <button type="button" className="om-btn danger" style={{ padding: '3px 8px', fontSize: 11.5 }} onClick={() => onUninstallApp(a.title_id, a.title)}>Desinstalar</button>
                        </div>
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
          {(status?.disks || []).map((d) => (
            <div key={d.mount} style={{ marginBottom: 14 }}>
              <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', fontSize: 12.5 }}>
                <span><strong>{d.mount}</strong> <span style={{ color: 'var(--muted)' }}>({d.fs})</span></span>
                <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
                  <span className="mono" style={{ color: 'var(--muted)' }}>{d.free_gb.toFixed(1)} GB livres</span>
                  {d.mount.startsWith('/mnt/usb') && (
                    <button type="button" className="om-btn" style={{ padding: '2px 8px', fontSize: 11 }} onClick={() => onEjectUsb(d.mount)}>Ejetar</button>
                  )}
                </div>
              </div>
              <div className="om-bar"><div className="om-bar-fill" style={{ width: `${Math.min(100, d.used_pct)}%` }} /></div>
            </div>
          ))}
        </div>
      </div>
    </>
  );
}

export default HomeTab;