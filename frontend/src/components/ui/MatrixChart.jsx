import { memo } from 'react';

export const MatrixChart = memo(function MatrixChart({ history }) {
  const cols = 24;
  const rows = 10;
  const padded = Array.from({ length: cols }, (_, i) => {
    const idx = history.length - cols + i;
    return idx >= 0 ? history[idx] : 0;
  });

  return (
    <div className="om-matrix">
      {padded.map((temp, ci) => {
        const filled = temp > 0 ? Math.max(1, Math.min(rows, Math.round(((temp - 40) / 45) * rows))) : 0;
        const cls = temp >= 78 ? 'err' : temp >= 70 ? 'warn' : 'on';
        return (
          <div key={ci} className="om-matrix-col" title={temp > 0 ? `${temp} °C` : ''}>
            {Array.from({ length: rows }, (_, ri) => (
              <div key={ri} className={`om-cell ${ri < filled ? cls : ''}`} />
            ))}
          </div>
        );
      })}
    </div>
  );
});

export default MatrixChart;
