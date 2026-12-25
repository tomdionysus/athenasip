import { parseAttributes } from '../trunks/attributes';

/** The attributes routing scripts read, edited whole, as the node replaces them whole. */
export function AttributesField({ value, busy, onChange }: { value: string; busy: boolean; onChange: (value: string) => void }) {
  const parsed = parseAttributes(value);
  const problem = 'problem' in parsed ? parsed.problem : undefined;
  return (
    <>
      <label className="field">
        <span>Attributes</span>
        <textarea
          rows={5}
          value={value}
          disabled={busy}
          spellCheck={false}
          aria-invalid={problem ? true : undefined}
          onChange={(event) => onChange(event.target.value)}
        />
      </label>
      {problem
        ? <p className="field-hint field-problem">{problem}</p>
        : <p className="field-hint">Anything a routing script wants to know, in JSON. The node itself reads none of it. Empty for none.</p>}
    </>
  );
}
