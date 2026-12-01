// The first script: picks the language (this device's choice, else the browser's first the hub has, pt-BR to pt, else
// English) and loads its words before any other script runs, so the page never switches language.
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
