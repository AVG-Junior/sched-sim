"use strict";
(() => {
  const $ = id => document.getElementById(id);
  const tables = ["runs", "tasks", "cores", "transfers"];
  const columns = {
    runs: "run_id dag_id policy variant seed sigma n_p n_e v e rc makespan energy_dynamic sched_time_us cross_core_edges",
    tasks: "run_id task core dispatch start finish planned_start planned_finish ready data_ready lft miss",
    cores: "run_id core kind busy wait idle",
    transfers: "run_id src dst src_core dst_core bytes start arrive",
    settings: "run_id"
  };
  const numeric = new Set(("sigma n_p n_e v e rc makespan energy_dynamic sched_time_us cross_core_edges " +
    "task core dispatch start finish planned_start planned_finish ready data_ready lft miss busy wait idle " +
    "src dst src_core dst_core bytes arrive offline_plan_us").split(" "));
  const names = {"static-heft":"HEFT", "static-peft":"PEFT", "static-cpop":"CPOP", "round-robin":"Round Robin",
    "dynamic-eft":"Dynamic EFT", "dynamic-eft-wait":"Dynamic EFT · Wait",
    "dynamic-peft":"Dynamic PEFT", "dynamic-peft-wait":"Dynamic PEFT · Wait",
    "dynamic-peft-rank-only":"Rank OCT + EFT", "dynamic-peft-core-only":"Rank U + EFT + OCT",
    "fifo-eft":"FIFO + EFT", "edf-eft":"EDF + EFT", "static-pets":"PETS", weighted:"Weighted"};
  const fmt = x => x == null ? "—" : x.toLocaleString("en-US", {maximumFractionDigits:3});
  const us = x => x == null ? "—" : fmt(x) + " μs";
  const label = r => (names[r.policy] || r.policy) + (r.variant ? " · " + r.variant : "");
  const shortId = id => id.replace(/^[a-f0-9]{32}-(case\d+-\d+)$/, "$1");
  let dataset, current, comparison, inspected, taskId, request = 0, limit = 80;
  function el(tag, text, cls) {
    const node = document.createElement(tag);
    if (text != null) node.textContent = text;
    if (cls) node.className = cls;
    return node;
  }
  function readCSV(text, name) {
    // Engine CSV fields are ASCII, without embedded quotes, commas or line breaks.
    const lines = text.replace(/^\uFEFF/, "").trimEnd().split(/\r?\n/);
    const header = lines.shift().split(",");
    if (new Set(header).size !== header.length || columns[name].split(" ").some(k => !header.includes(k))) {
      throw Error(name + ".csv 欄位不完整或重複");
    }
    return lines.map((line, i) => {
      const fields = line.split(",");
      if (fields.length !== header.length) throw Error(name + ".csv 第 " + (i+2) + " 列欄位數錯誤");
      const row = Object.create(null);
      header.forEach((k, j) => {
        const val = fields[j];
        row[k] = numeric.has(k) ? (val === "" ? null : Number(val)) : val;
        if (typeof row[k] === "number" && !Number.isFinite(row[k])) throw Error(name + ".csv 數值錯誤：" + k);
      });
      if (!row.run_id) throw Error(name + ".csv 缺少 run_id");
      return row;
    });
  }
  function parse(raw) {
    const all = new Map();
    for (const name of tables) if (typeof raw[name] !== "string") throw Error("缺少 " + name + ".csv");
    for (const row of readCSV(raw.runs, "runs")) {
      if (all.has(row.run_id) || !Number.isInteger(row.rc)) throw Error("runs.csv 的 run_id 或 rc 錯誤");
      all.set(row.run_id, {run:row, tasks:[], cores:[], transfers:[], settings:null});
    }
    if (!all.size) throw Error("runs.csv 沒有實驗紀錄");
    for (const name of [...tables.slice(1), ...(raw.settings == null ? [] : ["settings"])]) {
      for (const row of readCSV(raw[name], name)) {
        const rec = all.get(row.run_id);
        if (!rec) throw Error(name + ".csv 含未知的 run_id：" + row.run_id);
        if (name === "settings") {
          if (rec.settings) throw Error("settings.csv 重複：" + row.run_id);
          rec.settings = row;
        } else {
          if (rec.run.rc !== 0) throw Error("失敗的實驗含明細：" + row.run_id);
          rec[name].push(row);
        }
      }
    }
    for (const rec of all.values()) {
      const r = rec.run;
      if (r.rc !== 0) continue;
      const coreIds = new Set(rec.cores.map(c => c.core));
      const taskIds = new Set(rec.tasks.map(t => t.task));
      if (rec.tasks.length !== r.v || rec.transfers.length !== r.e || rec.cores.length !== r.n_p + r.n_e ||
          !Number.isFinite(r.makespan) || r.makespan < 0 || coreIds.size !== rec.cores.length ||
          taskIds.size !== rec.tasks.length) throw Error(r.run_id + " 的任務、核心或相依邊筆數錯誤");
      for (const t of rec.tasks) {
        if (!Number.isInteger(t.task) || t.task < 0 || t.task >= r.v || !coreIds.has(t.core) ||
            [t.dispatch,t.start,t.finish].some(v => v == null || v < 0) ||
            t.dispatch > t.start || t.start > t.finish ||
            (t.planned_start == null) !== (t.planned_finish == null) ||
            (t.planned_start != null && (t.planned_start < 0 || t.planned_finish < t.planned_start))) {
          throw Error(r.run_id + " 的任務時間或核心錯誤");
        }
      }
      if (rec.transfers.some(e => !taskIds.has(e.src) || !taskIds.has(e.dst) ||
          !coreIds.has(e.src_core) || !coreIds.has(e.dst_core))) throw Error(r.run_id + " 的相依邊錯誤");
      rec.tasks.sort((a,b) => a.task-b.task);
      rec.cores.sort((a,b) => a.core-b.core);
    }
    return all;
  }
  function apply(raw) {
    const validated = parse(raw);
    dataset = validated;
    $("empty").hidden = true;
    $("app").hidden = false;
    $("dataset-count").textContent = dataset.size + " 筆實驗";
    $("search").value = "";
    limit = 80;
    const first = [...dataset.values()].find(rec => rec.run.rc === 0 && rec.run.policy === "static-heft");
    select((first || dataset.values().next().value).run.run_id);
    $("notice").hidden = true;
  }
  function list() {
    const query = $("search").value.trim().toLowerCase();
    const fragment = document.createDocumentFragment();
    let matches = 0;
    for (const rec of dataset.values()) {
      const r = rec.run;
      if (![r.run_id,r.dag_id,r.policy,r.variant,label(r)].join(" ").toLowerCase().includes(query)) continue;
      if (++matches > limit) continue;
      const btn = el("button", null, "run");
      btn.type = "button";
      btn.setAttribute("aria-current", String(current === rec));
      btn.append(el("b", label(r)), el("span", r.rc === 0 ? us(r.makespan) : "失敗"),
        el("small", shortId(r.run_id) + " · σ " + r.sigma + " · seed " + r.seed));
      btn.onclick = () => select(r.run_id);
      fragment.append(btn);
    }
    if (!matches) fragment.append(el("p","沒有符合的實驗"));
    $("runs").replaceChildren(fragment);
    $("count").textContent = String(matches);
    $("more").hidden = matches <= limit;
  }
  function keyValues(id, values) {
    const box = $(id);
    box.replaceChildren();
    for (const [key,value] of values) box.append(el("dt",key), el("dd",value));
  }
  function table(id, heads, records, empty) {
    const box = $(id);
    if (!records.length) { box.replaceChildren(el("small",empty)); return; }
    const tbl = el("table");
    const hr = tbl.createTHead().insertRow();
    for (const h of heads) hr.append(el("th",h));
    const body = tbl.createTBody();
    for (const record of records) {
      const tr = body.insertRow();
      for (const value of record) tr.append(el("td",value));
    }
    box.replaceChildren(tbl);
  }
  function select(id) {
    current = dataset.get(id);
    inspected = current;
    const r = current.run;
    list();
    $("context").textContent = r.dag_id + "  /  " + shortId(r.run_id);
    $("context").title = r.run_id;
    $("title").textContent = label(r);
    $("metadata").textContent = r.n_p + "P + " + r.n_e + "E　·　" + r.v + " 個任務　·　" +
      r.e + " 條相依邊　·　σ " + r.sigma + "　·　seed " + r.seed;
    const meta = current.settings;
    if (r.policy === "weighted" && meta?.beta != null) {
      $("metadata").textContent += "　·　β " + meta.beta + "　γ " + meta.gamma + "　δ " + meta.delta;
    }
    if (meta?.ema_lambda != null && meta?.bias_amplitude != null) {
      $("metadata").textContent += "　·　λ " + meta.ema_lambda + "　·　bias ±" + meta.bias_amplitude;
    }
    $("failed").hidden = r.rc === 0;
    $("success").hidden = r.rc !== 0;
    if (r.rc !== 0) { $("failed").textContent = "此實驗執行失敗（rc = " + r.rc + "），沒有排程時間軸。"; return; }
    const offline = current.settings?.offline_plan_us;
    const planned = current.tasks.some(t => t.planned_start != null);
    const needsPlan = planned || offline != null || r.policy.startsWith("static-") ||
        r.policy.startsWith("dynamic-peft");
    const total = r.sched_time_us == null || (needsPlan && offline == null) ? null :
        r.sched_time_us + (offline ?? 0);
    const metrics = [["Makespan",r.makespan,"μs"],["排程總耗時",total,"μs"],
      ["運算能耗",r.energy_dynamic,""],["跨核心相依邊",r.cross_core_edges,"條"]];
    $("metrics").replaceChildren(...metrics.map(([key,val,unit]) => {
      const box = el("div",null,"metric");
      box.append(el("span",key),el("strong",fmt(val)),el("em",val == null ? "" : unit));
      return box;
    }));
    keyValues("timing",[["離線建表",needsPlan ? us(offline) : "不適用"],["引擎排程決策",us(r.sched_time_us)],
      ["合計",us(total)]]);
    table("core-table",["核心","運算","等待","閒置","等待＋閒置"],current.cores.map(c =>
      [c.kind+" · "+c.core,fmt(c.busy),fmt(c.wait),fmt(c.idle),
        fmt(c.wait == null || c.idle == null ? null : c.wait + c.idle)]),"沒有核心");
    const options = document.createDocumentFragment();
    for (const t of current.tasks) { const o = el("option","Task " + t.task); o.value=t.task; options.append(o); }
    $("task").replaceChildren(options);
    taskId = current.tasks[0]?.task;
    const candidates = [...dataset.values()].filter(rec => canCompare(current, rec));
    const compare = $("compare");
    const empty = el("option", candidates.length ? "單欄" : "沒有同條件 run");
    empty.value = "";
    const previous = comparison?.run;
    compare.replaceChildren(empty, ...candidates.map(rec => {
      const o = el("option",label(rec.run) + " · " + shortId(rec.run.run_id));
      o.value = rec.run.run_id;
      return o;
    }));
    compare.disabled = !candidates.length;
    const matching = candidates.find(rec => rec.run.policy === previous?.policy &&
        rec.run.variant === previous.variant);
    compare.value = matching?.run.run_id ?? "";
    displayComparison();
  }
  function canCompare(left, right) {
    if (left === right || right.run.rc !== 0) return false;
    const keys = ["dag_id","seed","sigma","n_p","n_e","v","e"];
    return keys.every(key => left.run[key] === right.run[key]) &&
      (left.settings?.case_id || "") === (right.settings?.case_id || "");
  }
  function displayComparison() {
    comparison = dataset.get($("compare").value);
    if (inspected !== current) inspected = comparison || current;
    chart();
    inspect();
  }
  function chart() {
    const showPlan = $("plans").checked;
    const series = comparison ? [current, comparison] : [current];
    const paired = !!comparison;
    $("charts").classList.toggle("paired",paired);
    $("core-heading").textContent = paired ? "核心使用時間 · " + label(current.run) : "核心使用時間";
    $("comparison").hidden = $("gantt-title").hidden = $("comparison-delta").hidden = !paired;
    $("plan-control").hidden = !series.some(rec => rec.tasks.some(t => t.planned_start != null));
    $("plan-key").hidden = $("plan-control").hidden || !showPlan;
    let end = 0;
    for (const rec of series) {
      end = Math.max(end,rec.run.makespan);
      for (const t of rec.tasks) end = Math.max(end,t.finish,showPlan ? (t.planned_finish ?? 0) : 0);
    }
    drawChart(current,$("gantt"),end,showPlan);
    if (comparison) {
      const delta = comparison.run.makespan-current.run.makespan;
      $("gantt-title").textContent = label(current.run) + " · " + us(current.run.makespan);
      $("comparison-title").textContent = label(comparison.run) + " · " + us(comparison.run.makespan);
      $("comparison-delta").textContent = "Makespan（右 − 左） " + (delta > 0 ? "+" : "") + us(delta);
      const nonCompute = rec => rec.cores.every(c => c.wait != null && c.idle != null) ?
        rec.cores.reduce((sum,c) => sum + c.wait + c.idle,0) : null;
      const left = nonCompute(current), right = nonCompute(comparison);
      if (left != null && right != null) {
        const diff = right-left;
        $("comparison-delta").textContent += "　·　等待＋閒置（右 − 左） " + (diff > 0 ? "+" : "") + us(diff);
      }
      drawChart(comparison,$("gantt-compare"),end,showPlan);
    } else {
      $("gantt-compare").replaceChildren();
    }
  }
  function drawChart(rec, box, end, showPlan) {
    box.replaceChildren();
    const lanes = new Map(rec.cores.map(c => [c.core, []]));
    for (const t of rec.tasks) lanes.get(t.core).push(t);
    const percent = x => (end ? 100*x/end : 0) + "%";
    for (const c of rec.cores) {
      const row = el("div",null,"chartrow");
      const track = el("div",null,"track");
      row.append(el("div",c.kind + " · " + c.core,"lane-name"),track);
      for (const t of lanes.get(c.core)) {
        const bar = el("button",null,"bar" + (c.kind === "E" ? " ec" : ""));
        bar.dataset.task = t.task;
        bar.classList.toggle("selected",t.task === taskId);
        bar.style.left = percent(t.dispatch);
        bar.style.width = percent(t.finish-t.dispatch);
        bar.title = "Task " + t.task + " · 等待 " + us(t.start-t.dispatch) + " · 執行 " + us(t.start) + " – " + us(t.finish);
        bar.setAttribute("aria-label",bar.title);
        const waiting = el("span",null,"wait");
        waiting.style.width = (t.finish > t.dispatch ? 100*(t.start-t.dispatch)/(t.finish-t.dispatch) : 0) + "%";
        bar.append(waiting,el("span",t.task,"work"));
        bar.onclick = () => { inspected = rec; taskId = t.task; inspect(); };
        track.append(bar);
        if (showPlan && t.planned_start != null) {
          const plan = el("span",null,"ghost planned");
          plan.style.left = percent(t.planned_start);
          plan.style.width = percent(t.planned_finish-t.planned_start);
          track.append(plan);
        }
      }
      box.append(row);
    }
    const axis = el("div",null,"chartrow");
    const ticks = el("div",null,"ticks");
    for (let i=0; i<5; i++) { const tick = el("span",fmt(end*i/4)); tick.style.left=i*25+"%"; ticks.append(tick); }
    axis.append(el("small","μs"),ticks);
    box.append(axis);
  }
  function inspect() {
    const t = inspected.tasks.find(t => t.task === taskId);
    if (!t) return;
    $("task").value = String(taskId);
    $("task-heading").textContent = comparison ? "任務明細 · " + label(inspected.run) : "任務明細";
    document.querySelectorAll("#charts .bar.selected").forEach(bar => bar.classList.remove("selected"));
    document.querySelectorAll('#charts [data-task="'+taskId+'"]').forEach(bar => bar.classList.add("selected"));
    keyValues("task-info",[["核心",String(t.core)],["前驅完成 / 資料到齊",us(t.ready)+" / "+us(t.data_ready)],
      ["派工 / 開始 / 完成",[t.dispatch,t.start,t.finish].map(us).join(" / ")],
      ["計畫起訖",t.planned_start == null ? "—" : us(t.planned_start)+" – "+us(t.planned_finish)],
      ["截止 / 是否逾期",t.lft == null ? "—" : us(t.lft)+" / "+(t.miss ? "是" : "否")]]);
    table("edges",["來源任務","核心路徑","Bytes","到達 μs"],
      inspected.transfers.filter(e=>e.dst===taskId).map(e=>[e.src,e.src_core+" → "+e.dst_core,fmt(e.bytes),fmt(e.arrive)]),
      "入口任務，沒有前驅");
  }
  function notify(error) { $("notice").textContent = error.message; $("notice").hidden = false; }
  async function importFiles(files) {
    const version = ++request;
    try {
      const raw = Object.create(null);
      for (const f of files) {
        const name = f.name.toLowerCase().replace(/\.csv$/,"");
        if (![...tables,"settings"].includes(name)) continue;
        if (name in raw) throw Error("重複的檔名：" + f.name);
        raw[name] = await f.text();
      }
      if (version === request) apply(raw);
    } catch (e) { if (version === request) notify(e); }
  }
  $("choose").onclick = $("import").onclick = () => $("files").click();
  $("files").onchange = e => { if (e.target.files.length) importFiles(Array.from(e.target.files)); e.target.value=""; };
  $("search").oninput = () => { limit=80; list(); };
  $("more").onclick = () => { limit+=80; list(); };
  $("task").onchange = e => { taskId=Number(e.target.value); inspect(); };
  $("plans").onchange = chart;
  $("compare").onchange = displayComparison;
  const embedded = $("dataset");
  if (embedded) { try { apply(JSON.parse(embedded.textContent)); } catch (e) { notify(e); } }
  else if (/^https?:$/.test(location.protocol)) {
    $("example").hidden = false;
    $("example").onclick = async () => {
      const version = ++request;
      try {
        const pairs = await Promise.all(tables.map(async name => {
          const resp = await fetch("../tests/expected/csv/" + name + ".csv");
          if (!resp.ok) throw Error("找不到專案範例，請匯入本機 CSV");
          return [name, await resp.text()];
        }));
        if (version === request) apply(Object.fromEntries(pairs));
      } catch (e) { if (version === request) notify(e); }
    };
  }
})();
