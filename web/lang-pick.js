// The first script: picks the language (this device's choice, else the browser's first the hub has, pt-BR to pt, else
// English) and loads its words before any other script runs, so the page never switches language.
// The look chosen on this browser, set before the page is drawn: light, dark or glass; none follows the device.
try {
  const look = localStorage.getItem("look");
  if (look == "light" || look == "dark" || look == "glass") document.documentElement.dataset.look = look;
} catch (e) {}
// Each hidden field, such as a password, gets an eye at its end that shows what was typed, and hides it again: hidden
// until asked, as someone may be looking on. Each page calls it with its own words for the eye, once they are loaded.
function passwordEyes(showWords, hideWords) {
  const EYE = '<path d="M2 12s3.5-7 10-7 10 7 10 7-3.5 7-10 7S2 12 2 12z"/><circle cx="12" cy="12" r="3"/>';
  const icon = (shown) =>
    '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" ' +
    'stroke-linejoin="round" aria-hidden="true">' +
    EYE +
    (shown ? "" : '<path d="M3 3l18 18"/>') +
    "</svg>";
  for (const input of document.querySelectorAll('input[type="password"]')) {
    const box = document.createElement("span"),
      eye = document.createElement("button");
    box.className = "pwBox";
    eye.type = "button";
    eye.className = "pwEye";
    const show = (shown) => {
      input.type = shown ? "text" : "password";
      eye.innerHTML = icon(shown);
      eye.title = eye.ariaLabel = shown ? hideWords : showWords;
      eye.setAttribute("aria-pressed", shown);
    };
    eye.onclick = () => show(input.type == "password");
    input.replaceWith(box);
    box.append(input, eye);
    show(false);
  }
}
const LANGUAGES = { en: "English" }; // tools/embed_web.py puts every language offered here
const LANG = (() => {
  let chosen = "";
  try {
    chosen = localStorage.getItem("lang") || "";
  } catch (e) {}
  // Its own languages only: a name such as "constructor", kept on this device, is not one, though the object has it.
  const offered = (code) => Object.prototype.hasOwnProperty.call(LANGUAGES, code);
  if (offered(chosen)) return chosen;
  const preferred =
    navigator.languages && navigator.languages.length ? navigator.languages : [navigator.language || ""];
  for (const p of preferred) {
    const code = String(p).toLowerCase();
    if (offered(code)) return code;
    if (offered(code.split("-")[0])) return code.split("-")[0];
  }
  return "en";
})();
if (LANG != "en") {
  // The setup page, served over the hub's open setup network, gets only its own few phrases.
  const which = document.documentElement.dataset.words ? "-" + document.documentElement.dataset.words : "";
  // Written in pieces, so neither the build nor the parser takes it for a script tag of the page.
  document.write("<scr" + 'ipt src="/lang?file=' + LANG + which + '"></scr' + "ipt>");
}
