import { fmtSize } from '../../utils/format';

export function SavesTab({
  lib,
  status,
  onTabChange,
  onLoadFiles,
  onAutoBackupToggle,
}) {
  return (
    <div className="om-card">
      <div className="om-card-head">
        <span className="om-card-label">Save Data (/user/home/*/savedata)</span>
        <button
          className={`om-btn ${status?.auto_backup_saves ? 'primary' : ''}`}
          onClick={onAutoBackupToggle}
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
                    <button className="om-btn" onClick={() => { onTabChange('files'); onLoadFiles(s.path); }}>Abrir Pasta</button>
                    <a className="om-btn primary" href={'/api/files/zip?path=' + encodeURIComponent(s.path)}>Baixar .zip</a>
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

export default SavesTab;