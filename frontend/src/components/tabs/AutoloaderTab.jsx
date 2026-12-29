export function AutoloaderTab({
  status,
  autoloadSeq,
  onRunAutoloader,
  onSaveAutoload,
}) {
  const moveItem = (index, direction) => {
    const target = index + direction;
    if (target < 0 || target >= autoloadSeq.length) return;
    const next = [...autoloadSeq];
    [next[index], next[target]] = [next[target], next[index]];
    onSaveAutoload(next);
  };

  const addItem = (name) => {
    if (autoloadSeq.includes(name)) return;
    onSaveAutoload([...autoloadSeq, name]);
  };

  return (
    <div className="om-card">
      <div className="om-card-head">
        <div>
          <span className="om-card-label">Autoloader (/data/orbismgr/autoload.txt)</span>
          <div style={{ fontSize: 12, color: 'var(--muted)', marginTop: 4 }}>
            Nota: este arquivo controla a sequência executada pelo <strong>OrbisMgr</strong> via{' '}
            <span className="mono">elfldr:9021</span> e é independente do{' '}
            <span className="mono">payloads.ini</span> do GoldHEN.
          </div>
        </div>
        <button type="button" className="om-btn primary" onClick={onRunAutoloader}>Executar Sequência</button>
      </div>
      <div className="om-grid-eq">
        <div>
          <div className="om-kpi-top" style={{ marginBottom: 8 }}>Disponíveis</div>
          {(status?.payloads || []).length === 0 ? (
            <div style={{ fontSize: 13, color: 'var(--muted)' }}>Nenhum payload disponível em /data/payloads</div>
          ) : (
            (status?.payloads || []).map((p) => {
              const alreadyAdded = autoloadSeq.includes(p.name);
              return (
                <div key={p.name} style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 8, padding: '8px 0', borderBottom: '1px solid var(--border)' }}>
                  <span className="mono">{p.name}</span>
                  <button
                    type="button"
                    className="om-btn"
                    disabled={alreadyAdded}
                    onClick={() => addItem(p.name)}
                  >
                    {alreadyAdded ? 'Adicionado' : '+ Adicionar'}
                  </button>
                </div>
              );
            })
          )}
        </div>
        <div>
          <div className="om-kpi-top" style={{ marginBottom: 8 }}>Fila de Boot ({autoloadSeq.length})</div>
          {autoloadSeq.length === 0 ? (
            <div style={{ fontSize: 13, color: 'var(--muted)' }}>Nenhum payload na sequência</div>
          ) : (
            autoloadSeq.map((name, i) => (
              <div key={name} style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 8, padding: '8px 0', borderBottom: '1px solid var(--border)' }}>
                <span className="mono">{i + 1}. {name}</span>
                <div className="om-cell-actions">
                  <button
                    type="button"
                    className="om-icon-btn"
                    aria-label={`Mover ${name} para cima`}
                    title="Mover para cima"
                    disabled={i === 0}
                    onClick={() => moveItem(i, -1)}
                  >
                    ↑
                  </button>
                  <button
                    type="button"
                    className="om-icon-btn"
                    aria-label={`Mover ${name} para baixo`}
                    title="Mover para baixo"
                    disabled={i === autoloadSeq.length - 1}
                    onClick={() => moveItem(i, 1)}
                  >
                    ↓
                  </button>
                  <button
                    type="button"
                    className="om-btn danger"
                    onClick={() => onSaveAutoload(autoloadSeq.filter((_, idx) => idx !== i))}
                  >
                    Remover
                  </button>
                </div>
              </div>
            ))
          )}
        </div>
      </div>
    </div>
  );
}

export default AutoloaderTab;
