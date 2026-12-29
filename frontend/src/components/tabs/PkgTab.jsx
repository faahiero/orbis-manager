import { fmtSize } from '../../utils/format';

export function PkgTab({
  pkgs,
  pcPkgs,
  status,
  postAction,
  manualPkgPath,
  onRefresh,
  onRefreshPc,
  onUploadAndInstall,
  onPostActionChange,
  onAutoDeleteToggle,
  onManualPathChange,
  onInstallPkg,
  onInstallPcPkg,
  onClearQueue,
}) {
  const pcPull = status?.pkg_job?.pc_pull;
  const pcFiles = (pcPkgs?.files || []).filter((f) => {
    const n = (f?.name || '').toLowerCase();
    return n.endsWith('.pkg') || n.endsWith('.fpkg');
  });
  const pcPulling = pcPull?.state === 'downloading';

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 14 }}>
      <div className="om-card">
        <div className="om-card-head">
          <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
            <span className="om-card-label">Disponíveis no PC (SuperPSX)</span>
            {pcPkgs?.ok ? (
              <span className="om-pill green mono">{pcPkgs.host}:{pcPkgs.port}</span>
            ) : (
              <span className="om-pill red">
                {pcPkgs?.host ? `Offline (${pcPkgs.host}:${pcPkgs.port})` : 'PC não configurado'}
              </span>
            )}
          </div>
          <button className="om-btn" onClick={onRefreshPc}>Atualizar PC</button>
        </div>

        {pcPull && pcPull.state !== 'idle' && (
          <div style={{ padding: '10px 12px', marginBottom: 12, borderRadius: 8, background: 'var(--panel-2)', border: '1px solid var(--border)', fontSize: 12.5 }}>
            <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 8, marginBottom: pcPulling ? 6 : 0 }}>
              <span>
                <strong>PC → PS4:</strong>{' '}
                {pcPulling
                  ? `Copiando do PC (${pcPull.percent || 0}%)`
                  : pcPull.state === 'done'
                    ? 'Cópia concluída (enviado para fila de instalação)'
                    : `Erro: ${pcPull.error || 'falha na transferência'}`}{' '}
                — <span className="mono">{pcPull.name}</span>
              </span>
              {pcPull.total > 0 && (
                <span className="mono" style={{ fontSize: 11.5, color: 'var(--muted)' }}>
                  {fmtSize(pcPull.downloaded || 0)} / {fmtSize(pcPull.total)}
                </span>
              )}
            </div>
            {pcPulling && (
              <div style={{ width: '100%', height: 6, borderRadius: 999, background: 'var(--cell-off)', overflow: 'hidden' }}>
                <div style={{ width: `${Math.min(100, Math.max(0, pcPull.percent || 0))}%`, height: '100%', background: 'var(--blue)', transition: 'width 0.3s ease' }} />
              </div>
            )}
          </div>
        )}

        {!pcPkgs?.ok ? (
          <div style={{ color: 'var(--muted)', fontSize: 13 }}>
            {pcPkgs?.error || 'Abra o SuperPSX Downloader no PC e libere a porta 8000 no firewall para ver os .pkg baixados aqui.'}
          </div>
        ) : pcFiles.length === 0 ? (
          <div style={{ color: 'var(--muted)', fontSize: 13 }}>
            Nenhum arquivo .pkg/.fpkg encontrado na pasta downloads do SuperPSX.
          </div>
        ) : (
          <div className="om-table-wrap">
            <table className="om-table">
              <thead><tr><th>Arquivo</th><th>Tamanho</th><th style={{ textAlign: 'right' }}>Ação</th></tr></thead>
              <tbody>
                {pcFiles.map((f) => (
                  <tr key={f.name}>
                    <td className="mono">{f.name}</td>
                    <td className="mono">{fmtSize(f.size)}</td>
                    <td style={{ textAlign: 'right' }}>
                      <button
                        className="om-btn primary"
                        disabled={pcPulling}
                        onClick={() => onInstallPcPkg(f.name)}
                      >
                        {pcPulling && pcPull.name === f.name ? `Copiando (${pcPull.percent || 0}%)` : 'Instalar no PS4'}
                      </button>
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
          <span className="om-card-label">Instalador &amp; Fila de PKG (/data, /data/pkg, USB)</span>
          <div style={{ display: 'flex', gap: 8 }}>
            <button className="om-btn" onClick={onRefresh}>Atualizar Lista</button>
            <label className="om-btn primary">
              Enviar &amp; Instalar .PKG <input type="file" accept=".pkg,.fpkg" className="sr-only" onChange={onUploadAndInstall} />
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
    </div>
  );
}

export default PkgTab;
