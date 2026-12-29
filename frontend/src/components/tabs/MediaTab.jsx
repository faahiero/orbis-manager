import { fmtSize } from '../../utils/format';

export function MediaTab({
  lib,
  onOpenPreview,
}) {
  return (
    <div className="om-card">
      <div className="om-card-head"><span className="om-card-label">Capturas &amp; Clipes (/user/av_contents)</span></div>
      {lib.media.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhuma mídia encontrada</div> : (
        <div className="om-table-wrap">
          <table className="om-table">
            <thead><tr><th>Arquivo</th><th>Tipo</th><th>Tamanho</th><th>Ações</th></tr></thead>
            <tbody>
              {lib.media.map((m) => (
                <tr key={m.path || m.name}>
                  <td className="mono">{m.name}</td>
                  <td>{m.type}</td>
                  <td className="mono">{fmtSize(m.size)}</td>
                  <td>
                    <div className="om-cell-actions">
                      <button type="button" className="om-btn" onClick={() => onOpenPreview(m.path, m.name, m.size)}>Ver</button>
                      <a className="om-btn" href={'/api/files/download?path=' + encodeURIComponent(m.path)}>Baixar</a>
                    </div>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}
    </div>
  );
}

export default MediaTab;
