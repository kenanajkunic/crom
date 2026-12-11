/* Theme switching: dark by default, light follows the system until the
   visitor picks one. Loaded in <head> before the stylesheets so the first
   paint is already correct. */
(() => {
  const KEY = 'crom.theme';
  const root = document.documentElement;
  const query = window.matchMedia('(prefers-color-scheme: light)');
  const meta = document.querySelector('meta[name="theme-color"]');
  const colors = { dark: '#0d0e10', light: '#f7f5f1' };

  function saved() {
    try {
      const value = localStorage.getItem(KEY);
      return value === 'light' || value === 'dark' ? value : null;
    } catch (_) {
      return null;
    }
  }

  function system() {
    return query.matches ? 'light' : 'dark';
  }

  function current() {
    return root.dataset.theme === 'light' ? 'light' : 'dark';
  }

  function apply(theme) {
    root.dataset.theme = theme;
    if (meta) meta.setAttribute('content', colors[theme]);
    const next = theme === 'light' ? 'dark' : 'light';
    for (const button of document.querySelectorAll('[data-theme-toggle]')) {
      button.setAttribute('aria-label', `Switch to ${next} theme`);
      button.title = `Switch to ${next} theme`;
    }
  }

  apply(saved() || system());

  query.addEventListener?.('change', () => {
    if (!saved()) apply(system());
  });

  document.addEventListener('DOMContentLoaded', () => {
    /* The buttons are parsed after this head script, so sync their labels
       now that they exist. */
    apply(current());
    for (const button of document.querySelectorAll('[data-theme-toggle]')) {
      button.addEventListener('click', () => {
        const next = current() === 'light' ? 'dark' : 'light';
        try { localStorage.setItem(KEY, next); } catch (_) { /* ignore */ }
        apply(next);
      });
    }
  });
})();
