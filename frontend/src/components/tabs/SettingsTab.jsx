import { useState } from 'react';
import { fmtSize } from '../../utils/format';

export function SettingsTab({
  status,
  fanRules,
  cleanupItems,
  theme,
  lang,
  manualTemp,
  alertTemp,
  onSetTheme,
  onSetLang,
  onSetFan,
  onSetManualTemp,
  onSetAlertTemp,
  onSaveFanRule,
  onDeleteFanRule,
  onScanCleanup,
  onDeleteCleanupItem,
}) {
  const [ruleTid, setRuleTid] = useState('');
  const [ruleMode, setRuleMode] = useState('cool');

  const isTempDirty =
    typeof status?.fan?.target_temp === 'number' && manualTemp !== status.fan.target_temp;

  return (
    <>
      <div className="om-grid-eq">
        <div className="om-card">
          <div className="om-card-head"><span className="om-card-label">Controle Térmico (PS4 Slim)</span></div>
          <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', marginBottom: 14 }}>
            <button type="button" className={`om-btn ${status?.fan?.mode === 'stock' ? 'primary' : ''}`} onClick={() => { onSetManualTemp(79); onSetFan('mode=stock'); }}>Padrão Sony (79°C)</button>
            <button type="button" className={`om-btn ${status?.fan?.mode === 'silent' ? 'primary' : ''}`} onClick={() => { onSetManualTemp(76); onSetFan('mode=silent'); }}>Silencioso (76°C)</button>
            <button type="button" className={`om-btn ${status?.fan?.mode === 'balanced' ? 'primary' : ''}`} onClick={() => { onSetManualTemp(70); onSetFan('mode=balanced'); }}>Balanceado (70°C)</button>
            <button type="button" className={`om-btn ${status?.fan?.mode === 'cool' ? 'primary' : ''}`} onClick={() => { onSetManualTemp(62); onSetFan('mode=cool'); }}>Frio (62°C)</button>
          </div>
          <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
            <span className="om-kpi-top">Alvo manual: {manualTemp} °C</span>
            {isTempDirty && (
              <span className="om-pill warn">Não aplicado (atual: {status.fan.target_temp}°C)</span>
            )}
          </div>
          <div style={{ display: 'flex', gap: 10, alignItems: 'center', margin: '8px 0 14px' }}>
            <input
              type="range"
              aria-label="Temperatura alvo manual"
              min="55"
              max="79"
              value={manualTemp}
              onChange={(e) => onSetManualTemp(Number(e.target.value))}
              style={{ flex: 1 }}
            />
            <button
              type="button"
              className="om-btn primary"
              onClick={() => onSetFan(`mode=manual&target=${manualTemp}`)}
            >
              Aplicar
            </button>
          </div>
          <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
            <span style={{ fontSize: 12, color: 'var(--muted)' }}>Alerta acima de:</span>
            <input
              className="om-input mono"
              type="number"
              aria-label="Temperatura de alerta"
              min="60"
              max="85"
              value={alertTemp}
              onChange={(e) => onSetAlertTemp(Number(e.target.value))}
              style={{ width: 76 }}
            />
            <button type="button" className="om-btn" onClick={() => onSetFan(`alert=${alertTemp}`)}>Salvar</button>
          </div>
        </div>

        <div className="om-card">
          <div className="om-card-head"><span className="om-card-label">Aparência &amp; Hardware</span></div>
          <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', marginBottom: 14 }}>
            <button type="button" className={`om-btn ${theme === 'light' ? 'primary' : ''}`} onClick={() => onSetTheme('light')}>Claro</button>
            <button type="button" className={`om-btn ${theme === 'dark' ? 'primary' : ''}`} onClick={() => onSetTheme('dark')}>Escuro</button>
            <button type="button" className={`om-btn ${lang === 'pt' ? 'primary' : ''}`} onClick={() => onSetLang('pt')}>PT-BR</button>
            <button type="button" className={`om-btn ${lang === 'en' ? 'primary' : ''}`} onClick={() => onSetLang('en')}>EN-US</button>
          </div>
          <div style={{ fontSize: 12.5, color: 'var(--muted)', marginBottom: 4 }}>Console: <strong style={{ color: 'var(--text)' }}>PlayStation 4 Slim (OrbisOS)</strong></div>
          <div style={{ fontSize: 12.5, color: 'var(--muted)' }}>HTTP: <strong className="mono" style={{ color: 'var(--text)' }}>7070</strong> • elfldr: <strong className="mono" style={{ color: 'var(--text)' }}>127.0.0.1:9021</strong></div>
        </div>
      </div>

      <div className="om-grid-eq">
        <div className="om-card">
          <div className="om-card-head"><span className="om-card-label">Perfil de Fan Automático por Jogo</span></div>
          <form
            style={{ display: 'flex', gap: 8, flexWrap: 'wrap', marginBottom: 12 }}
            onSubmit={async (e) => {
              e.preventDefault();
              const tid = ruleTid.trim().toUpperCase();
              if (!tid) return;
              const ok = await onSaveFanRule(tid, ruleMode);
              if (ok !== false) setRuleTid('');
            }}
          >
            <input
              className="om-input mono"
              value={ruleTid}
              onChange={(e) => setRuleTid(e.target.value)}
              placeholder="TitleID (ex: CUSA00001)"
              style={{ flex: 1, minWidth: 140 }}
            />
            <select className="om-input" value={ruleMode} onChange={(e) => setRuleMode(e.target.value)}>
              <option value="cool">Frio (62°C)</option>
              <option value="balanced">Balanceado (70°C)</option>
              <option value="silent">Silencioso (76°C)</option>
              <option value="stock">Padrão Sony (79°C)</option>
            </select>
            <button type="submit" className="om-btn primary">Salvar Regra</button>
          </form>
          {fanRules.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhuma regra cadastrada</div> : (
            <div className="om-table-wrap">
              <table className="om-table">
                <thead><tr><th>TitleID</th><th>Perfil</th><th>Ação</th></tr></thead>
                <tbody>
                  {fanRules.map((r) => (
                    <tr key={r.title_id}>
                      <td className="mono">{r.title_id}</td><td><span className="om-pill blue">{r.mode}</span></td>
                      <td><button type="button" className="om-btn danger" onClick={() => onDeleteFanRule(r.title_id)}>Remover</button></td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          )}
        </div>

        <div className="om-card">
          <div className="om-card-head">
            <span className="om-card-label">Limpeza Rápida (.tmp / .log / .pkg)</span>
            <button type="button" className="om-btn" onClick={onScanCleanup}>Escanear</button>
          </div>
          {cleanupItems.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhum arquivo temporário encontrado</div> : (
            <div className="om-table-wrap">
              <table className="om-table">
                <thead><tr><th>Arquivo</th><th>Tipo</th><th>Tamanho</th><th>Ação</th></tr></thead>
                <tbody>
                  {cleanupItems.map((c) => (
                    <tr key={c.path || c.name}>
                      <td className="mono">{c.name}</td>
                      <td><span className={`om-pill ${c.kind === 'pkg' ? 'blue' : ''}`}>{c.kind === 'pkg' ? 'PKG' : 'TEMP/LOG'}</span></td>
                      <td className="mono">{fmtSize(c.size)}</td>
                      <td><button type="button" className="om-btn danger" onClick={() => onDeleteCleanupItem(c.path)}>Apagar</button></td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          )}
        </div>
      </div>
    </>
  );
}

export default SettingsTab;
