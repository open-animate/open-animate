// The Python docs' script: search, the lists' filter, Copy, and the place on the page. Made by make_docs.py: edit it there.
"use strict";

// ---------- Copy ----------
document.querySelectorAll(".copy").forEach((button) => {
  const label = button.querySelector("span");
  button.addEventListener("click", async () => {
    try {
      await navigator.clipboard.writeText(button.closest(".code").querySelector("pre").textContent);
      label.textContent = "Copied";
    } catch {
      label.textContent = "Couldn't copy";
    }
    setTimeout(() => { label.textContent = "Copy"; }, 1500);
  });
});

// ---------- The list of pages: folded on a phone, always open beside the text ----------
const side = document.querySelector(".side");
if (side) {
  const phone = matchMedia("(max-width: 760px)");
  const fit = () => { side.open = !phone.matches; };
  phone.addEventListener("change", fit);
  fit();
  const here = side.querySelector("[aria-current]");
  if (here && !phone.matches) side.scrollTop = here.offsetTop - side.offsetTop - side.clientHeight / 2;
}

// ---------- On this page ----------
const marks = [...document.querySelectorAll(".toc a")];
if (marks.length) {
  const heads = marks.map((a) => document.getElementById(decodeURIComponent(a.hash.slice(1))));
  const follow = () => {
    let at = 0;
    heads.forEach((head, i) => { if (head && !head.closest("[hidden]") && head.getBoundingClientRect().top < 140) at = i; });
    if (innerHeight + scrollY >= document.documentElement.scrollHeight - 4) at = heads.length - 1;
    marks.forEach((a, i) => a.classList.toggle("on", i === at));
  };
  addEventListener("scroll", follow, { passive: true });
  follow();
}

// ---------- Filtering a page's list ----------
const filter = document.querySelector(".filter input");
if (filter) {
  const items = [...document.querySelectorAll(".art [data-item]")];
  const count = document.querySelector(".filter .n");
  const empty = document.querySelector(".empty");
  const run = () => {
    const words = filter.value.toLowerCase().split(/\s+/).filter(Boolean);
    let left = 0;
    for (const item of items) {
      const text = item.dataset.item;
      item.hidden = !words.every((w) => text.includes(w));
      if (!item.hidden) left++;
    }
    document.querySelectorAll(".art .tbl").forEach((t) => { t.hidden = !t.querySelector("[data-item]:not([hidden])"); });
    document.querySelectorAll(".art section").forEach((s) => { s.hidden = !s.querySelector("[data-item]:not([hidden])"); });
    if (count) count.textContent = count.dataset.n.replace("#", String(left));
    empty.hidden = left > 0;
  };
  filter.addEventListener("input", run);
  // A link to something the filter has hidden shows it again.
  addEventListener("hashchange", () => { if (filter.value) { filter.value = ""; run(); document.querySelector(location.hash)?.scrollIntoView(); } });
}

// ---------- Search ----------
const dialog = document.querySelector("dialog.find");
if (dialog) {
  const input = dialog.querySelector("input");
  const hits = dialog.querySelector(".hits");
  let index = null;
  let picked = 0;

  const open = async () => {
    if (!dialog.open) dialog.showModal();
    input.select();
    if (!index) {
      try {
        index = await (await fetch("search.json")).json();
      } catch {
        hits.innerHTML = '<p class="none">Search couldn\'t load. Check your connection and try again.</p>';
        return;
      }
      show();
    }
  };
  const esc = (s) => s.replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);
  const lit = (text, words) => {
    if (!words.length) return esc(text);
    const find = new RegExp("(" + words.map((w) => w.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")).join("|") + ")", "ig");
    return text.split(find).map((part, i) => (i % 2 ? `<mark>${esc(part)}</mark>` : esc(part))).join("");
  };

  // Each entry: [kind, name, link, text]. A name that starts with what is typed comes first, then one that holds it,
  // then a text that does.
  function find(words) {
    const found = [];
    index.forEach((entry, order) => {
      const name = entry[1].toLowerCase();
      const last = name.split("(")[0].split(".").pop();
      const text = entry[3].toLowerCase();
      let score = 0;
      for (const w of words) {
        const s = last === w ? 12 : last.startsWith(w) ? 8 : name.includes(w) ? 5 : name.replace(/_/g, " ").includes(w) ? 4 : text.includes(w) ? 1 : 0;
        if (!s) return;
        score += s;
      }
      if (entry[0] === "Guides") score += 3;
      found.push({ entry, score, order });
    });
    return found.sort((a, b) => b.score - a.score || a.entry[1].length - b.entry[1].length || a.order - b.order);
  }

  function show() {
    if (!index) return;
    const words = input.value.toLowerCase().split(/\s+/).filter(Boolean);
    const found = words.length ? find(words) : index.filter((e) => e[0] === "Guides" && !e[2].includes("#")).map((entry) => ({ entry }));
    const groups = new Map();
    for (const { entry } of found) {
      const list = groups.get(entry[0]) || groups.set(entry[0], []).get(entry[0]);
      if (list.length < 6) list.push(entry);
    }
    let out = "";
    for (const [kind, list] of groups) {
      out += `<div class="gh">${esc(kind)}</div>`;
      for (const [, name, link, text] of list) {
        out += `<a class="hit" role="option" href="${esc(link)}"><b${kind === "Guides" ? ' class="t"' : ""}>${lit(name, words)}</b><span>${lit(text, words)}</span></a>`;
      }
    }
    hits.innerHTML = out || `<p class="none">Nothing matches “${esc(input.value)}”.</p>`;
    hits.scrollTop = 0;
    pick(0);
  }
  function pick(i) {
    const all = [...hits.querySelectorAll(".hit")];
    if (!all.length) return;
    picked = (i + all.length) % all.length;
    all.forEach((a, n) => a.setAttribute("aria-selected", String(n === picked)));
    all[picked].scrollIntoView({ block: "nearest" });
  }

  document.querySelectorAll("[data-search]").forEach((b) => b.addEventListener("click", open));
  input.addEventListener("input", show);
  input.addEventListener("keydown", (e) => {
    if (e.key === "ArrowDown" || e.key === "ArrowUp") { e.preventDefault(); pick(picked + (e.key === "ArrowDown" ? 1 : -1)); }
    if (e.key === "Enter") { e.preventDefault(); hits.querySelectorAll(".hit")[picked]?.click(); }
  });
  hits.addEventListener("click", (e) => { if (e.target.closest(".hit")) dialog.close(); });
  dialog.addEventListener("click", (e) => { if (e.target === dialog) dialog.close(); });
  dialog.querySelector(".in button").addEventListener("click", () => dialog.close());
  addEventListener("keydown", (e) => {
    const typing = /^(INPUT|TEXTAREA|SELECT)$/.test(document.activeElement?.tagName);
    if ((e.key.toLowerCase() === "k" && (e.ctrlKey || e.metaKey)) || (e.key === "/" && !typing)) { e.preventDefault(); open(); }
  });
}
