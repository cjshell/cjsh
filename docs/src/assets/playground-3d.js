// docs/hooks/playground.py adds this script to the page in docs/crt-playground.
// The page shows the session of the playground page, so a change of view keeps the shell.
if (parent.playground) {
  window.Worker = function (url) {
    return parent.playground.connect(...url.hash.slice(1).split("x").map(Number))
  }
  // The playground page is the flat view.
  new MutationObserver(() => {
    if (!document.body.classList.contains("flat-mode")) return
    // The page disables its button if it cannot draw the monitor.
    if (document.querySelector(".toggle-flat").disabled) parent.playground.remove()
    else parent.playground.close()
  }).observe(document.body, { attributeFilter: ["class"] })
} else {
  location.replace("../#3d")
}
