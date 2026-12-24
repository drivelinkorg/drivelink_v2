// Tables and code blocks scroll sideways when they are wider than the page. This makes those,
// and only those, reachable with Tab, so the arrow keys can scroll them (handbook/D-65).
const blocks = document.querySelectorAll<HTMLElement>('.sl-markdown-content :is(table, pre)');

const update = (block: HTMLElement) => {
  if (block.scrollWidth > block.clientWidth || block.scrollHeight > block.clientHeight) block.tabIndex = 0;
  else block.removeAttribute('tabindex');
};

const observer = new ResizeObserver((entries) => entries.forEach((entry) => update(entry.target as HTMLElement)));
blocks.forEach((block) => observer.observe(block));
