import { useEffect, useMemo, useRef, useState } from 'react';
import { fmtSize, joinPath } from '../../utils/format';
import { canPreviewFile } from '../../utils/preview';

function buildBreadcrumbs(path) {
  const clean = (path || '/').replace(/\/+/g, '/');
  const trimmed = clean.length > 1 ? clean.replace(/\/+$/, '') : clean;
  if (trimmed === '/' || trimmed === '.') {
    return [{ label: '/', path: '/' }];
  }
  const parts = trimmed.split('/').filter(Boolean);
  const crumbs = [{ label: '/', path: '/' }];
  let acc = '';
  for (const part of parts) {
    acc += '/' + part;
    crumbs.push({ label: part, path: acc });
  }
  return crumbs;
}

export function FilesTab({
  quickPaths,
  browsePath,
  entries,
  canGoBack = false,
  canGoForward = false,
  onBackClick,
  onForwardClick,
  onRefreshClick,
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
  const [editingPath, setEditingPath] = useState(false);
  const [draftPath, setDraftPath] = useState(browsePath);
  const [filter, setFilter] = useState('');
  const [sortBy, setSortBy] = useState('name'); // 'name' | 'size'
  const [sortDir, setSortDir] = useState('asc'); // 'asc' | 'desc'
  const inputRef = useRef(null);

  useEffect(() => {
    setDraftPath(browsePath);
    setFilter('');
    setEditingPath(false);
  }, [browsePath]);

  useEffect(() => {
    if (editingPath && inputRef.current) {
      inputRef.current.focus();
      inputRef.current.select();
    }
  }, [editingPath]);

  const crumbs = useMemo(() => buildBreadcrumbs(browsePath), [browsePath]);
  const atRoot = browsePath === '/' || browsePath === '' || browsePath === '.';

  const { visibleEntries, folderCount, fileCount } = useMemo(() => {
    const q = filter.trim().toLowerCase();
    let folders = 0;
    let files = 0;
    const filtered = [];
    for (const e of entries) {
      if (e.is_dir) folders++;
      else files++;
      if (!q || e.name.toLowerCase().includes(q)) {
        filtered.push(e);
      }
    }
    filtered.sort((a, b) => {
      if (a.is_dir !== b.is_dir) return a.is_dir ? -1 : 1;
      let cmp = 0;
      if (sortBy === 'size' && !a.is_dir) {
        cmp = (a.size || 0) - (b.size || 0);
      } else {
        cmp = a.name.localeCompare(b.name, 'pt-BR', { sensitivity: 'base', numeric: true });
      }
      return sortDir === 'asc' ? cmp : -cmp;
    });
    return { visibleEntries: filtered, folderCount: folders, fileCount: files };
  }, [entries, filter, sortBy, sortDir]);

  const toggleSort = (col) => {
    if (sortBy === col) {
      setSortDir((d) => (d === 'asc' ? 'desc' : 'asc'));
    } else {
      setSortBy(col);
      setSortDir(col === 'size' ? 'desc' : 'asc');
    }
  };

  const sortArrow = (col) => (sortBy === col ? (sortDir === 'asc' ? ' ▲' : ' ▼') : '');

  const submitPath = (e) => {
    e.preventDefault();
    const next = draftPath.trim() || '/';
    setEditingPath(false);
    if (onPathChange) onPathChange({ target: { value: next } });
    onGoClick(next);
  };

  return (
    <div className="om-card om-explorer">
      {/* Quick-access favorites */}
      <div className="om-explorer-favs">
        {(() => {
          const normBrowse = (browsePath || '').replace(/\/+$/, '') || '/';
          const activeQuick = quickPaths
            .map((qp) => (qp || '').replace(/\/+$/, '') || '/')
            .filter((qp) => normBrowse === qp || (qp !== '/' && normBrowse.startsWith(qp + '/')))
            .sort((a, b) => b.length - a.length)[0];
          return quickPaths.map((p) => {
            const normP = (p || '').replace(/\/+$/, '') || '/';
            const active = normP === activeQuick;
            return (
              <button
                key={p}
                type="button"
                className={`om-btn om-fav-btn ${active ? 'primary' : ''}`}
                onClick={() => onQuickPathClick(p)}
              >
                <span aria-hidden="true">📁</span> {p}
              </button>
            );
          });
        })()}
      </div>

      {/* Explorer navigation bar */}
      <div className="om-explorer-toolbar">
        <div className="om-nav-btns" role="group" aria-label="Navegação de pastas">
          <button
            type="button"
            className="om-icon-btn"
            disabled={!canGoBack}
            onClick={onBackClick}
            title="Voltar (histórico)"
            aria-label="Voltar"
          >
            <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2.2" strokeLinecap="round" strokeLinejoin="round">
              <path d="M19 12H5" />
              <path d="m12 19-7-7 7-7" />
            </svg>
          </button>
          <button
            type="button"
            className="om-icon-btn"
            disabled={!canGoForward}
            onClick={onForwardClick}
            title="Avançar (histórico)"
            aria-label="Avançar"
          >
            <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2.2" strokeLinecap="round" strokeLinejoin="round">
              <path d="M5 12h14" />
              <path d="m12 5 7 7-7 7" />
            </svg>
          </button>
          <button
            type="button"
            className="om-icon-btn"
            disabled={atRoot}
            onClick={onUpClick}
            title="Subir um nível"
            aria-label="Subir pasta"
          >
            <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2.2" strokeLinecap="round" strokeLinejoin="round">
              <path d="M12 19V5" />
              <path d="m5 12 7-7 7 7" />
            </svg>
          </button>
          <button
            type="button"
            className="om-icon-btn"
            onClick={onRefreshClick}
            title="Atualizar pasta"
            aria-label="Atualizar"
          >
            <svg width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2.2" strokeLinecap="round" strokeLinejoin="round">
              <path d="M21 12a9 9 0 1 1-2.64-6.36" />
              <path d="M21 3v6h-6" />
            </svg>
          </button>
        </div>

        {/* Breadcrumb / editable address bar */}
        {editingPath ? (
          <form onSubmit={submitPath} className="om-addr-form">
            <input
              ref={inputRef}
              className="om-input mono om-addr-input"
              value={draftPath}
              onChange={(e) => setDraftPath(e.target.value)}
              onKeyDown={(e) => {
                if (e.key === 'Escape') {
                  setDraftPath(browsePath);
                  setEditingPath(false);
                }
              }}
              aria-label="Caminho da pasta"
            />
            <button type="submit" className="om-btn primary">Ir</button>
            <button
              type="button"
              className="om-btn"
              onClick={() => {
                setDraftPath(browsePath);
                setEditingPath(false);
              }}
            >
              Cancelar
            </button>
          </form>
        ) : (
          <div
            className="om-addr-bar"
            onDoubleClick={() => setEditingPath(true)}
            title="Clique em uma pasta ou dê duplo clique para digitar um caminho"
          >
            <nav className="om-crumbs mono" aria-label="Caminho atual">
              {crumbs.map((c, idx) => (
                <span key={c.path} className="om-crumb-seg">
                  {idx > 0 && <span className="om-crumb-sep" aria-hidden="true">›</span>}
                  <button
                    type="button"
                    className={`om-crumb-btn ${idx === crumbs.length - 1 ? 'current' : ''}`}
                    onClick={() => onQuickPathClick(c.path)}
                    aria-current={idx === crumbs.length - 1 ? 'location' : undefined}
                  >
                    {c.label}
                  </button>
                </span>
              ))}
            </nav>
            <button
              type="button"
              className="om-addr-edit"
              onClick={() => setEditingPath(true)}
              title="Editar caminho manualmente"
              aria-label="Editar caminho"
            >
              <svg width="13" height="13" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                <path d="M12 20h9" />
                <path d="M16.5 3.5a2.1 2.1 0 0 1 3 3L7 19l-4 1 1-4Z" />
              </svg>
            </button>
          </div>
        )}

        {/* Filter & primary actions */}
        <div className="om-explorer-actions">
          <input
            type="search"
            className="om-input om-explorer-filter"
            placeholder="Filtrar nesta pasta..."
            value={filter}
            onChange={(e) => setFilter(e.target.value)}
            aria-label="Filtrar arquivos nesta pasta"
          />
          <button type="button" className="om-btn" onClick={onMkdirClick}>+ Nova Pasta</button>
          <label className="om-btn primary">
            ↑ Upload <input type="file" className="sr-only" onChange={onUploadChange} />
          </label>
        </div>
      </div>

      {/* File listing */}
      <div className="om-table-wrap">
        <table className="om-table om-explorer-table">
          <thead>
            <tr>
              <th>
                <button type="button" className="om-sort-btn" onClick={() => toggleSort('name')}>
                  Nome{sortArrow('name')}
                </button>
              </th>
              <th style={{ width: 120 }}>
                <button type="button" className="om-sort-btn" onClick={() => toggleSort('size')}>
                  Tamanho{sortArrow('size')}
                </button>
              </th>
              <th style={{ textAlign: 'right' }}>Ações</th>
            </tr>
          </thead>
          <tbody>
            {visibleEntries.length === 0 ? (
              <tr>
                <td colSpan={3} style={{ textAlign: 'center', color: 'var(--muted)', padding: '24px 12px' }}>
                  {entries.length === 0
                    ? 'Esta pasta está vazia.'
                    : `Nenhum item corresponde a "${filter}".`}
                </td>
              </tr>
            ) : (
              visibleEntries.map((e) => {
                const full = e.path || joinPath(browsePath, e.name);
                return (
                  <tr key={full} className={e.is_dir ? 'om-row-dir' : 'om-row-file'}>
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
                        <button
                          type="button"
                          className="om-file-link mono"
                          onClick={() => onOpenPreview(full, e.name, e.size)}
                          title={canPreviewFile(e.name, e.size) ? `Visualizar ${e.name}` : `Baixar ${e.name}`}
                        >
                          <span aria-hidden="true">📄</span>
                          <span>{e.name}</span>
                        </button>
                      )}
                    </td>
                    <td className="mono" style={{ color: e.is_dir ? 'var(--muted)' : 'inherit' }}>
                      {e.is_dir ? 'Pasta' : fmtSize(e.size)}
                    </td>
                    <td>
                      <div className="om-cell-actions">
                        {e.is_dir ? (
                          <a className="om-btn" href={'/api/files/zip?path=' + encodeURIComponent(full)}>Baixar .zip</a>
                        ) : (
                          <>
                            {canPreviewFile(e.name, e.size) && (
                              <button type="button" className="om-btn" onClick={() => onOpenPreview(full, e.name, e.size)}>Preview</button>
                            )}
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
              })
            )}
          </tbody>
        </table>
      </div>

      {/* Status footer */}
      <div className="om-explorer-status">
        <span>
          {folderCount} {folderCount === 1 ? 'pasta' : 'pastas'} • {fileCount} {fileCount === 1 ? 'arquivo' : 'arquivos'}
          {filter.trim() ? ` • exibindo ${visibleEntries.length}` : ''}
        </span>
        <span className="mono" style={{ opacity: 0.8 }}>{browsePath}</span>
      </div>
    </div>
  );
}

export default FilesTab;
