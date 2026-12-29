import { fmtSize, joinPath } from '../../utils/format';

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
          <button key={p} type="button" className="om-btn" onClick={() => onQuickPathClick(p)}>{p}</button>
        ))}
      </div>
      <form
        onSubmit={(e) => {
          e.preventDefault();
          onGoClick();
        }}
        style={{ display: 'flex', gap: 8, flexWrap: 'wrap', marginBottom: 14 }}
      >
        <input className="om-input mono" value={browsePath} onChange={onPathChange} style={{ flex: 1, minWidth: 160 }} />
        <button type="submit" className="om-btn">Ir</button>
        <button type="button" className="om-btn" onClick={onUpClick}>Subir</button>
        <button type="button" className="om-btn" onClick={onMkdirClick}>Nova Pasta</button>
        <label className="om-btn primary">
          Upload <input type="file" className="sr-only" onChange={onUploadChange} />
        </label>
      </form>
      <div className="om-table-wrap">
        <table className="om-table">
          <thead><tr><th>Nome</th><th>Tamanho</th><th>Ações</th></tr></thead>
          <tbody>
            {entries.map((e) => {
              const full = e.path || joinPath(browsePath, e.name);
              return (
                <tr key={full}>
                  <td className="mono">
                    {e.is_dir ? (
                      <button
                        type="button"
                        className="om-file-link mono"
                        onClick={() => onQuickPathClick(full)}
                        title={`Abrir pasta ${e.name}`}
                      >
                        <span aria-hidden="true">📁</span>
                        <span>{e.name}</span>
                      </button>
                    ) : (
                      <span className="om-file-label">
                        <span aria-hidden="true">📄</span>
                        <span>{e.name}</span>
                      </span>
                    )}
                  </td>
                  <td className="mono">{e.is_dir ? '-' : fmtSize(e.size)}</td>
                  <td>
                    <div className="om-cell-actions">
                      {e.is_dir ? (
                        <a className="om-btn" href={'/api/files/zip?path=' + encodeURIComponent(full)}>Baixar .zip</a>
                      ) : (
                        <>
                          <button type="button" className="om-btn" onClick={() => onOpenPreview(full, e.name, e.size)}>Preview</button>
                          <a className="om-btn" href={'/api/files/download?path=' + encodeURIComponent(full)}>Baixar</a>
                          <button type="button" className="om-btn" onClick={() => onCopyClick(full)}>Copiar</button>
                        </>
                      )}
                      <button type="button" className="om-btn" onClick={() => onRenameClick(full)}>Renomear</button>
                      <button type="button" className="om-btn danger" onClick={() => onDeleteClick(full)}>Apagar</button>
                    </div>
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
