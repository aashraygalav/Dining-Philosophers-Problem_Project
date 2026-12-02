/*
 * Circular Dining Philosophers SVG Visualizer + Interactive Inspector + Zoom/Pan.
 * Renders actual C backend snapshot states (never fabricates thread state).
 */
(() => {
  const SVG_NS = "http://www.w3.org/2000/svg";

  function svgEl(tag, attrs = {}) {
    const el = document.createElementNS(SVG_NS, tag);
    for (const [k, v] of Object.entries(attrs)) {
      el.setAttribute(k, String(v));
    }
    return el;
  }

  class SimulatorView {
    constructor() {
      this.svg = document.getElementById("dp-table-svg");
      this.viewport = document.getElementById("table-viewport");
      this.panZoomLayer = document.getElementById("svg-pan-zoom-layer");
      this.edgesLayer = document.getElementById("svg-edges-layer");
      this.forksLayer = document.getElementById("svg-forks-layer");
      this.philsLayer = document.getElementById("svg-phils-layer");
      this.centerHud = document.getElementById("svg-center-hud");
      this.fxLayer = document.getElementById("svg-fx-layer");

      this.n = 5;
      this.algo = "hierarchy";
      this.selectedTarget = null; // { kind: "phil" | "fork", id: number }
      this.latestSnapshot = null;
      this.prevForkOwners = [];

      // Visualization pacing queue (visualization only — never alters C execution)
      this.visSpeed = 1.0;
      this.queue = [];
      this.lastRenderTime = 0;
      this.rafId = null;

      // Zoom / Pan state
      this.scale = 1;
      this.tx = 0;
      this.ty = 0;
      this.dragging = false;
      this.dragStart = { x: 0, y: 0, tx: 0, ty: 0 };

      this._initZoomPan();
      this.buildGeometry(5, "hierarchy");
    }

    _initZoomPan() {
      const applyTransform = () => {
        this.panZoomLayer.setAttribute(
          "transform",
          `translate(${this.tx.toFixed(1)} ${this.ty.toFixed(1)}) scale(${this.scale.toFixed(3)})`
        );
      };

      this.applyTransform = applyTransform;

      document.getElementById("btn-zoom-in").addEventListener("click", () => {
        this.scale = Math.min(3.5, this.scale * 1.2);
        applyTransform();
      });
      document.getElementById("btn-zoom-out").addEventListener("click", () => {
        this.scale = Math.max(0.55, this.scale / 1.2);
        applyTransform();
      });
      document.getElementById("btn-zoom-fit").addEventListener("click", () => {
        this.scale = 1;
        this.tx = 0;
        this.ty = 0;
        applyTransform();
      });

      this.viewport.addEventListener("wheel", (e) => {
        e.preventDefault();
        const factor = e.deltaY < 0 ? 1.12 : 0.89;
        this.scale = Math.max(0.55, Math.min(3.5, this.scale * factor));
        applyTransform();
      }, { passive: false });

      this.viewport.addEventListener("pointerdown", (e) => {
        if (e.target.closest(".phil-node") || e.target.closest(".fork-node")) return;
        this.dragging = true;
        this.dragStart = { x: e.clientX, y: e.clientY, tx: this.tx, ty: this.ty };
        this.viewport.setPointerCapture(e.pointerId);
      });

      this.viewport.addEventListener("pointermove", (e) => {
        if (!this.dragging) return;
        const rect = this.viewport.getBoundingClientRect();
        const vbRatio = 840 / Math.max(1, Math.min(rect.width, rect.height));
        this.tx = this.dragStart.tx + (e.clientX - this.dragStart.x) * vbRatio;
        this.ty = this.dragStart.ty + (e.clientY - this.dragStart.y) * vbRatio;
        applyTransform();
      });

      const stopDrag = () => {
        this.dragging = false;
      };
      this.viewport.addEventListener("pointerup", stopDrag);
      this.viewport.addEventListener("pointercancel", stopDrag);
    }

    setVisSpeed(speed) {
      this.visSpeed = Math.max(0.25, Math.min(4.0, Number(speed) || 1.0));
    }

    clearQueue() {
      this.queue = [];
      if (this.rafId) {
        cancelAnimationFrame(this.rafId);
        this.rafId = null;
      }
    }

    enqueueSnapshot(snap) {
      if (!snap) return;
      if (this.visSpeed >= 1.0) {
        // Immediate live rendering when speed >= 1x
        this.queue = [];
        this.renderSnapshot(snap);
        return;
      }
      // Slow-motion pacing queue without touching C backend timings
      if (this.queue.length > 80) {
        this.queue.shift();
      }
      this.queue.push(snap);
      if (!this.rafId) {
        const tick = (now) => {
          const interval = 65 / this.visSpeed;
          if (this.queue.length > 0 && now - this.lastRenderTime >= interval) {
            this.lastRenderTime = now;
            const nextSnap = this.queue.shift();
            this.renderSnapshot(nextSnap);
          }
          if (this.queue.length > 0) {
            this.rafId = requestAnimationFrame(tick);
          } else {
            this.rafId = null;
          }
        };
        this.rafId = requestAnimationFrame(tick);
      }
    }

    buildGeometry(n, algo) {
      this.n = Math.max(2, Math.min(120, Number(n) || 5));
      this.algo = algo || "hierarchy";
      this.prevForkOwners = new Array(this.n).fill(-1);

      this.edgesLayer.textContent = "";
      this.forksLayer.textContent = "";
      this.philsLayer.textContent = "";
      this.centerHud.textContent = "";
      this.fxLayer.textContent = "";

      const N = this.n;
      let rPhil = 290;
      let rFork = 212;
      let philR = 25;
      let forkR = 14;
      let showSub = true;
      let fontMain = 12;

      if (N > 12 && N <= 24) {
        rPhil = 312; rFork = 228; philR = 17; forkR = 10.5; fontMain = 10; showSub = true;
      } else if (N > 24 && N <= 48) {
        rPhil = 338; rFork = 258; philR = 11; forkR = 7.5; fontMain = 8; showSub = false;
      } else if (N > 48) {
        rPhil = 362; rFork = 292; philR = 7.5; forkR = 5.2; fontMain = 6.5; showSub = false;
      }

      this.philCoords = [];
      this.forkCoords = [];
      this.philNodes = [];
      this.forkNodes = [];
      this.edgeEls = [];

      // Fork F_f sits between P_{(f-1+N)%N} and P_f -> angle at (f - 0.5)
      for (let f = 0; f < N; f++) {
        const ang = -Math.PI / 2 + (2 * Math.PI * (f - 0.5)) / N;
        const x = rFork * Math.cos(ang);
        const y = rFork * Math.sin(ang);
        this.forkCoords.push({ x, y });

        const g = svgEl("g", {
          class: "fork-node is-free",
          transform: `translate(${x.toFixed(1)} ${y.toFixed(1)})`,
          tabindex: "0",
          role: "button",
          "aria-label": `Inspect Fork F${f}`,
        });
        const badge = svgEl("rect", {
          class: "fork-badge",
          x: -forkR,
          y: -forkR,
          width: forkR * 2,
          height: forkR * 2,
          rx: Math.max(3, forkR * 0.32),
        });
        g.appendChild(badge);

        const lbl = svgEl("text", {
          class: "phil-label",
          "font-size": Math.max(6, fontMain - 2),
          y: 0,
        });
        lbl.textContent = N <= 48 ? `F${f}` : `${f}`;
        g.appendChild(lbl);

        const stateTag = svgEl("text", {
          class: "phil-sub",
          "font-size": Math.max(6, fontMain - 3),
          y: forkR + 10,
        });
        stateTag.textContent = "";
        if (N <= 24) g.appendChild(stateTag);

        g.addEventListener("click", () => this.selectTarget("fork", f));
        g.addEventListener("keydown", (e) => {
          if (e.key === "Enter" || e.key === " ") {
            e.preventDefault();
            this.selectTarget("fork", f);
          }
        });
        this.forksLayer.appendChild(g);
        this.forkNodes.push({ g, badge, lbl, stateTag });
      }

      // Edge lines per fork (owner tether & request indicator) + per phil wait line
      for (let f = 0; f < N; f++) {
        const tether = svgEl("line", { class: "edge-beam is-held", opacity: 0 });
        const reqLine = svgEl("line", {
          class: "edge-beam is-wait",
          opacity: 0,
          "marker-end": "url(#arrow-req)",
        });
        this.edgesLayer.appendChild(tether);
        this.edgesLayer.appendChild(reqLine);
        this.edgeEls.push({ tether, reqLine });
      }
      this.philWaitLines = [];
      for (let i = 0; i < N; i++) {
        const wline = svgEl("line", {
          class: "edge-beam is-wait",
          opacity: 0,
          "marker-end": "url(#arrow-req)",
        });
        this.edgesLayer.appendChild(wline);
        this.philWaitLines.push(wline);
      }

      // Philosophers P_0 .. P_{N-1}
      for (let i = 0; i < N; i++) {
        const ang = -Math.PI / 2 + (2 * Math.PI * i) / N;
        const x = rPhil * Math.cos(ang);
        const y = rPhil * Math.sin(ang);
        this.philCoords.push({ x, y });

        const g = svgEl("g", {
          class: "phil-node state-THINKING",
          transform: `translate(${x.toFixed(1)} ${y.toFixed(1)})`,
          tabindex: "0",
          role: "button",
          "aria-label": `Inspect Philosopher P${i}`,
        });
        const circle = svgEl("circle", {
          class: "phil-circle",
          r: philR,
        });
        g.appendChild(circle);

        const lbl = svgEl("text", {
          class: "phil-label",
          "font-size": fontMain,
          y: showSub ? -3 : 0,
        });
        lbl.textContent = N <= 48 ? `P${i}` : `${i}`;
        g.appendChild(lbl);

        const sub = svgEl("text", {
          class: "phil-sub",
          "font-size": Math.max(7, fontMain - 3),
          y: 10,
        });
        sub.textContent = "0";
        if (showSub) g.appendChild(sub);

        g.addEventListener("click", () => this.selectTarget("phil", i));
        g.addEventListener("keydown", (e) => {
          if (e.key === "Enter" || e.key === " ") {
            e.preventDefault();
            this.selectTarget("phil", i);
          }
        });
        this.philsLayer.appendChild(g);
        this.philNodes.push({ g, circle, lbl, sub });
      }

      // Center HUD
      const hudTitle = svgEl("text", {
        x: 0,
        y: -18,
        "text-anchor": "middle",
        fill: "#2DD4BF",
        "font-family": "var(--font-mono)",
        "font-size": 14,
        "font-weight": 700,
      });
      hudTitle.textContent = algo === "chandy_misra" ? "CHANDY-MISRA" : "RESOURCE HIERARCHY";
      const hudSub = svgEl("text", {
        x: 0,
        y: 6,
        "text-anchor": "middle",
        fill: "#F1F5F9",
        "font-family": "var(--font-mono)",
        "font-size": 19,
        "font-weight": 700,
      });
      hudSub.textContent = `N = ${N}`;
      const hudMeals = svgEl("text", {
        x: 0,
        y: 28,
        "text-anchor": "middle",
        fill: "#94A3B8",
        "font-family": "var(--font-mono)",
        "font-size": 12,
      });
      hudMeals.textContent = "Ready to run";
      this.centerHud.appendChild(hudTitle);
      this.centerHud.appendChild(hudSub);
      this.centerHud.appendChild(hudMeals);
      this.hudNodes = { hudTitle, hudSub, hudMeals };

      // Toggle CM-only legend visibility
      document.querySelectorAll(".cm-only-legend").forEach((el) => {
        el.hidden = algo !== "chandy_misra";
      });
    }

    selectTarget(kind, id) {
      this.selectedTarget = { kind, id };
      this.philNodes.forEach((n, idx) => {
        n.g.classList.toggle("is-selected", kind === "phil" && idx === id);
      });
      this.forkNodes.forEach((n, idx) => {
        n.g.classList.toggle("is-selected", kind === "fork" && idx === id);
      });
      this.renderInspector();
    }

    renderSnapshot(snap) {
      if (!snap || !snap.philosophers || !snap.forks) return;
      if (snap.n !== this.n || snap.algo !== this.algo) {
        this.buildGeometry(snap.n, snap.algo);
      }
      this.latestSnapshot = snap;
      const isCM = snap.algo === "chandy_misra";

      this.hudNodes.hudMeals.textContent = `Meals: ${snap.total_meals} · Jain: ${snap.total_meals > 0 ? snap.jain.toFixed(3) : "—"}`;

      // Update philosophers
      snap.philosophers.forEach((p, idx) => {
        const node = this.philNodes[idx];
        if (!node) return;
        node.g.setAttribute("class", `phil-node state-${p.state}${this.selectedTarget?.kind === "phil" && this.selectedTarget.id === idx ? " is-selected" : ""}`);
        node.sub.textContent = `${p.meals}`;

        const wline = this.philWaitLines[idx];
        if ((p.state === "WAITING" || p.state === "HUNGRY") && p.waiting_fork >= 0 && this.forkCoords[p.waiting_fork]) {
          const pc = this.philCoords[idx];
          const fc = this.forkCoords[p.waiting_fork];
          wline.setAttribute("x1", pc.x.toFixed(1));
          wline.setAttribute("y1", pc.y.toFixed(1));
          wline.setAttribute("x2", fc.x.toFixed(1));
          wline.setAttribute("y2", fc.y.toFixed(1));
          wline.setAttribute("opacity", "0.85");
        } else {
          wline.setAttribute("opacity", "0");
        }
      });

      // Update forks and ownership/transfer beams
      snap.forks.forEach((fk, fIdx) => {
        const fNode = this.forkNodes[fIdx];
        const edge = this.edgeEls[fIdx];
        if (!fNode || !edge) return;

        let cls = "fork-node ";
        let tag = "";
        if (isCM) {
          cls += fk.dirty ? "is-dirty" : "is-clean";
          tag = `${fk.dirty ? "D" : "C"}·P${fk.owner}`;
        } else {
          cls += fk.owner >= 0 ? "is-held" : "is-free";
          tag = fk.owner >= 0 ? `P${fk.owner}` : "Free";
        }
        fNode.g.setAttribute("class", cls);
        fNode.stateTag.textContent = tag;

        const fc = this.forkCoords[fIdx];
        if (fk.owner >= 0 && this.philCoords[fk.owner]) {
          const oc = this.philCoords[fk.owner];
          const ownerPhil = snap.philosophers[fk.owner];
          const isEating = ownerPhil && ownerPhil.state === "EATING";
          const ownerChanged = this.prevForkOwners[fIdx] !== -1 && this.prevForkOwners[fIdx] !== fk.owner;

          edge.tether.setAttribute("x1", fc.x.toFixed(1));
          edge.tether.setAttribute("y1", fc.y.toFixed(1));
          edge.tether.setAttribute("x2", oc.x.toFixed(1));
          edge.tether.setAttribute("y2", oc.y.toFixed(1));
          edge.tether.setAttribute(
            "class",
            `edge-beam ${ownerChanged ? "is-xfer" : isEating ? "is-eat" : "is-held"}`
          );
          edge.tether.setAttribute("opacity", isEating ? "0.95" : isCM ? "0.45" : "0.8");
        } else {
          edge.tether.setAttribute("opacity", "0");
        }

        if (isCM && fk.request_by >= 0 && this.philCoords[fk.request_by]) {
          const rc = this.philCoords[fk.request_by];
          edge.reqLine.setAttribute("x1", rc.x.toFixed(1));
          edge.reqLine.setAttribute("y1", rc.y.toFixed(1));
          edge.reqLine.setAttribute("x2", fc.x.toFixed(1));
          edge.reqLine.setAttribute("y2", fc.y.toFixed(1));
          edge.reqLine.setAttribute("opacity", "0.9");
        } else {
          edge.reqLine.setAttribute("opacity", "0");
        }

        this.prevForkOwners[fIdx] = fk.owner;
      });

      this.renderInspector();
    }

    renderInspector() {
      const container = document.getElementById("inspector-body");
      if (!this.selectedTarget || !this.latestSnapshot) {
        return;
      }
      const snap = this.latestSnapshot;
      const { kind, id } = this.selectedTarget;
      container.textContent = "";

      const rows = [];
      if (kind === "phil" && snap.philosophers[id]) {
        const p = snap.philosophers[id];
        const left = id;
        const right = (id + 1) % snap.n;
        const first = Math.min(left, right);
        const second = Math.max(left, right);

        rows.push(["Thread", `Philosopher P${p.id}`]);
        rows.push(["Current State", p.state]);
        rows.push(["Meals Completed", `${p.meals}`]);
        rows.push(["Average Wait", `${p.avg_wait_ms.toFixed(3)} ms`]);
        rows.push(["Max Wait", `${p.max_wait_ms.toFixed(3)} ms`]);
        if (snap.algo === "hierarchy") {
          rows.push(["Acquisition Order", `1st: F${first} (lower) → 2nd: F${second} (higher)`]);
        } else {
          const lf = snap.forks[left];
          const rf = snap.forks[right];
          rows.push([`Left Fork F${left}`, `Owner P${lf.owner} (${lf.dirty ? "Dirty" : "Clean"})`]);
          rows.push([`Right Fork F${right}`, `Owner P${rf.owner} (${rf.dirty ? "Dirty" : "Clean"})`]);
        }
      } else if (kind === "fork" && snap.forks[id]) {
        const fk = snap.forks[id];
        const u = (id - 1 + snap.n) % snap.n;
        const v = id;
        rows.push(["Resource", `Fork F${fk.id}`]);
        rows.push(["Adjacent Philosophers", `P${u} (right) and P${v} (left)`]);
        rows.push(["Current Owner", fk.owner >= 0 ? `P${fk.owner}` : "Available (unlocked)"]);
        if (snap.algo === "chandy_misra") {
          rows.push(["Token Hygiene State", fk.dirty ? "DIRTY (must yield on request if idle)" : "CLEAN (holder has priority)"]);
          rows.push(["Pending Request", fk.request_by >= 0 ? `Requested by P${fk.request_by}` : "None"]);
        }
      }

      rows.forEach(([k, v]) => {
        const row = document.createElement("div");
        row.className = "verify-item";
        const keyEl = document.createElement("span");
        keyEl.className = "muted";
        keyEl.textContent = k;
        const valEl = document.createElement("strong");
        valEl.className = "tabular";
        valEl.textContent = v;
        row.appendChild(keyEl);
        row.appendChild(valEl);
        container.appendChild(row);
      });
    }
  }

  window.SimulatorView = SimulatorView;
})();
