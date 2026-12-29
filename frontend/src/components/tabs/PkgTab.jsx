import { fmtSize } from '../../utils/format';

export function PkgTab({
  pkgs,
  status,
  postAction,
  manualPkgPath,
  onRefresh,
  onUploadAndInstall,
  onPostActionChange,
  onAutoDeleteToggle,
  onManualPathChange,
  onInstallPkg,
  onClearQueue,
}) {
  return (
    <div className="om-card">
      <div className="om-card-head">
        <span className="om-card-label">Instalador &amp; Fila de PKG (/data, /data/pkg, USB)</span>
        <div style={{ display: 'flex', gap: 8 }}>
          <button className="om-btn" onClick={onRefresh}>Atualizar Lista</button>
          <label className="om-btn primary">
            Enviar &amp; Instalar .PKG <input type="file" accept=".pkg" className="sr-only" onChange={onUploadAndInstall} />
          </label>
        </div>
      </div>
      <div style={{ display: 'flex', gap: 8, alignItems: 'center', flexWrap: 'wrap', marginBottom: 12 }}>
        <span style={{ fontSize: 12, color: 'var(--muted)' }}>Ao terminar a fila:</span>
        <button className={`om-btn ${postAction === 'none' ? 'primary' : ''}`} onClick={() => onPostActionChange('none')}>Nada</button>
        <button className={`om-btn ${postAction === 'buzzer' ? 'primary' : ''}`} onClick={() => onPostActionChange('buzzer')}>Tocar Bip</button>
        <span style={{ marginLeft: 'auto', display: 'flex', alignItems: 'center', gap: 8 }}>
          <button
            className={`om-btn ${status?.pkg_job?.auto_delete ? 'primary' : ''}`}
            onClick={onAutoDeleteToggle}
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
              <button className="om-btn danger" style={{ padding: '3px 9px', fontSize: 11.5 }} onClick={onClearQueue}>Limpar Fila ({status.pkg_job.queue.length})</button>
            )}
          </div>
          {(status.pkg_job.queue || []).length > 0 && (
            <div className="mono" style={{ fontSize: 11.5, color: 'var(--muted)', marginTop: 6 }}>
              Na fila: {status.pkg_job.queue.join(' → ')}
            </div>
          )}
        </div>
      )}
      <form onSubmit={(e) => { e.preventDefault(); if (manualPkgPath) onInstallPkg(manualPkgPath); }} style={{ display: 'flex', gap: 8, marginBottom: 14 }}>
        <input className="om-input mono" value={manualPkgPath} onChange={onManualPathChange} placeholder="/data/jogo.pkg ou /mnt/usb0/jogo.pkg" style={{ flex: 1 }} />
        <button type="submit" className="om-btn">Enfileirar Caminho</button>
      </form>
      {pkgs.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhum arquivo .pkg encontrado em /data ou USB</div> : (
        <div className="om-table-wrap">
          <table className="om-table">
            <thead><tr><th>Arquivo</th><th>Title ID</th><th>Content ID</th><th>Tamanho</th><th>Ação</th></tr></thead>
            <tbody>
              {pkgs.map((p) => (
                <tr key={p.path || p.name}>
                  <td className="mono">{p.name}</td>
                  <td><span className="om-pill blue mono">{p.title_id}</span></td>
                  <td className="mono" style={{ fontSize: 11.5, color: 'var(--muted)' }}>{p.content_id}</td>
                  <td className="mono">{fmtSize(p.size)}</td>
                  <td><button className="om-btn primary" onClick={() => onInstallPkg(p.path)}>Instalar</button></td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}
    </div>
  );
}

export default PkgTab;