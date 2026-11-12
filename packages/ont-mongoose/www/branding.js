/* branding.js — REBRAND THE WHOLE UI FROM HERE.
 *
 * This is the only file you touch to change the look/identity. No need to edit
 * app.js, style.css or index.html. Reload the page after editing.
 *
 *   name        : app name — shown in the header, the login card and the browser tab.
 *   logoImg     : optional path to a logo image (PNG/SVG in www/, e.g. '/logo.png').
 *                 If set, it REPLACES the text name + dot. Leave '' to use the text.
 *   accent      : primary accent color in light mode (buttons, links, active nav).
 *   accentDark  : accent color in dark mode.
 *   loginNote   : optional small line under the brand on the login screen.
 *
 * For deeper theming (backgrounds, panels, borders, radius), edit the CSS variables
 * at the top of style.css — they cascade through the entire UI, light and dark.
 */
window.ONT_BRAND = {
  name:       'ZRV1',
  logoImg:    '',            // e.g. '/logo.svg'  — drop the file in www/
  accent:     '#0f8f83',     // light-mode accent (teal — telecom/embedded feel; change here to re-skin)
  accentDark: '#2dd4bf',     // dark-mode accent (brighter teal)
  loginNote:  '',            // e.g. 'Acme Fiber — technician portal'
  bgImg:      '',            // optional full-page background image, e.g. '/bg.jpg' (drop file in www/)
  bgFade:     0.86,          // 0..1 scrim over bgImg for legibility (0 = image full-strength, 1 = hidden)
};
