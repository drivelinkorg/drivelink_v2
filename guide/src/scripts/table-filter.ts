import { rowMatches } from './table-filter-core';

// Filters for <FilterBar>: without JavaScript the bar stays hidden and every row shows.
for (const bar of document.querySelectorAll<HTMLFormElement>('form.dl-filter')) {
  const scope = document.getElementById(bar.dataset.for ?? '');
  const count = bar.querySelector('output');
  if (!scope || !count) continue;
  const rows = Array.from(scope.querySelectorAll<HTMLTableRowElement>('tr[data-row]'));
  const texts = rows.map((row) => row.textContent ?? '');

  const apply = () => {
    const filters = Object.fromEntries([...new FormData(bar)].map(([key, value]) => [key, String(value).trim()]));
    let shown = 0;
    rows.forEach((row, index) => {
      row.hidden = !rowMatches(row.dataset, filters, texts[index]);
      if (!row.hidden) shown += 1;
    });
    // A group whose rows are all filtered out goes too.
    for (const group of scope.querySelectorAll<HTMLElement>('[data-filter-group]')) {
      group.hidden = !group.querySelector('tr[data-row]:not([hidden])');
    }
    count.textContent = `${shown} of ${rows.length} rows`;
  };

  bar.addEventListener('input', apply);
  bar.addEventListener('submit', (event) => event.preventDefault());
  bar.addEventListener('reset', () => setTimeout(apply));
  // A link to a row, or the browser's back button, must not land on a hidden one.
  window.addEventListener('hashchange', () => {
    const target = document.getElementById(decodeURIComponent(location.hash.slice(1)));
    if (target && scope.contains(target) && target.closest('[hidden]')) {
      bar.reset();
      setTimeout(() => target.scrollIntoView());
    }
  });
  bar.hidden = false;
  apply();
}
