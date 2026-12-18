import { fmtSize } from '../../utils/format';

export function FilesTab({
  quickPaths,
  browsePath,
  entries,
  onQuickPathClick,
  onPathChange,
  onGoClick,
  onUpClick,
  onMkdirClick,
  onUploadChange,
  onOpenPreview,
  onCopyClick,
  onRenameClick,
  onDeleteClick,
}) {
  return (
    <div className="om-card">
      <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap', marginBottom: 10 }}>
        {quickPaths.map((p) => (
          <button key={p} className="om-btn" onClick={() => onQuickPathClick(p)}>{p}</button>
        ))}
      </div>
      <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', marginBottom: 14 }}>
        <input className="om-input mono" value={browsePath} onChange={onPathChange} style={{ flex: 1, minWidth: 160 }} />
        <button className="om-btn" onClick={onGoClick}>Ir</button>
        <button className="om-btn" onClick={onUpClick}>Subir</button>
        <button className="om-btn" onClick={onMkdirClick}>Nova Pasta</button>
        <label className="om-btn primary">
          Upload <input type="file" style={{ display: 'none' }} onChange={onUploadChange} />
        </label>
      </div>
      <div className="om-table-wrap">
        <table className="om-table">
          <thead><tr><th>Nome</th><th>Tamanho</th><th>Ações</th></tr></thead>
          <tbody>
            {entries.map((e, i) => {
              return (
                <tr key={i}>
                  <td className="mono">{e.is_dir ? '📁 ' : '📄 '}{e.name}</td>
                  <td className="mono">{e.is_dir ? '-' : fmtSize(e.size)}</td>
                  <td style={{ display: 'flex', gap: 6, flexWrap: 'wrap' }}>
                    {e.is_dir ? (
                      <>
                        <button className="om-btn" onClick={() => onOpenPreview(e.path)}>Abrir</button>
                        <a className="om-btn" href={'/api/files/zip?path=' + encodeURIComponent(e.path)}>Baixar .zip</a>
                      </>
                    ) : (
                      <>
                        <button className="om-btn" onClick={() => onOpenPreview(e.path, e.name, e.size)}>Preview</button>
                        <a className="om-btn" href={'/api/files/download?path=' + encodeURIComponent(e.path)}>Baixar</a>
                        <button className="om-btn" onClick={() => onCopyClick(e.path)}>Copiar</button>
                      </>
                    )}
                    <button className="om-btn" onClick={() => onRenameClick(e.path)}>Renomear</button>
                    <button className="om-btn danger" onClick={() => onDeleteClick(e.path)}>Apagar</button>
                  </td>
                </tr>
              );
            })}
          </tbody>
        </table>
      </div>
    </div>
  );
}

export default FilesTab;