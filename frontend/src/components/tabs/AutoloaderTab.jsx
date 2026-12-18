export function AutoloaderTab({
  status,
  autoloadSeq,
  onRunAutoloader,
  onSaveAutoload,
}) {
  return (
    <div className="om-card">
      <div className="om-card-head">
        <span className="om-card-label">Autoloader (/data/orbismgr/autoload.txt)</span>
        <button className="om-btn primary" onClick={onRunAutoloader}>Executar Sequência</button>
      </div>
      <div className="om-grid-eq">
        <div>
          <div className="om-kpi-top" style={{ marginBottom: 8 }}>Disponíveis</div>
          {(status?.payloads || []).map((p, i) => (
            <div key={i} style={{ display: 'flex', justifyContent: 'space-between', padding: '8px 0', borderBottom: '1px solid var(--border)' }}>
              <span className="mono">{p.name}</span>
              <button className="om-btn" onClick={() => onSaveAutoload([...autoloadSeq, p.name])}>+ Adicionar</button>
            </div>
          ))}
        </div>
        <div>
          <div className="om-kpi-top" style={{ marginBottom: 8 }}>Fila de Boot ({autoloadSeq.length})</div>
          {autoloadSeq.map((name, i) => (
            <div key={i} style={{ display: 'flex', justifyContent: 'space-between', padding: '8px 0', borderBottom: '1px solid var(--border)' }}>
              <span className="mono">{i + 1}. {name}</span>
              <button className="om-btn danger" onClick={() => onSaveAutoload(autoloadSeq.filter((_, idx) => idx !== i))}>Remover</button>
            </div>
          ))}
        </div>
      </div>
    </div>
  );
}

export default AutoloaderTab;