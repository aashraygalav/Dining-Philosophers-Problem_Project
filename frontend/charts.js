/*
 * Chart.js Analytics & Comparison Renderer.
 * All chart datasets originate strictly from real C engine summary JSON outputs.
 */
(() => {
  const CHART_DEFAULTS = {
    gridColor: "rgba(148, 163, 184, 0.14)",
    tickColor: "#94A3B8",
    cyan: "#7FA4D4",
    cyanFill: "rgba(127, 164, 212, 0.28)",
    violet: "#2DD4BF",
    violetFill: "rgba(45, 212, 191, 0.28)",
    green: "#10B981",
    amber: "#F59E0B",
    red: "#EF4444",
  };

  class ChartsManager {
    constructor() {
      this.instances = {};
    }

    _hasChartJs() {
      return typeof window.Chart !== "undefined";
    }

    _destroy(id) {
      if (this.instances[id]) {
        this.instances[id].destroy();
        delete this.instances[id];
      }
    }

    _renderChart(canvasId, config) {
      const canvas = document.getElementById(canvasId);
      if (!canvas) return;
      if (!this._hasChartJs()) {
        const parent = canvas.parentElement;
        if (parent && !parent.querySelector(".chart-fallback")) {
          const p = document.createElement("p");
          p.className = "muted chart-fallback";
          p.textContent = "Chart.js CDN unavailable offline; inspect numerical metrics in the tables above.";
          parent.appendChild(p);
        }
        return;
      }
      this._destroy(canvasId);
      this.instances[canvasId] = new window.Chart(canvas, config);
    }

    _baseOptions(yTitle) {
      return {
        responsive: true,
        maintainAspectRatio: false,
        animation: { duration: 250 },
        plugins: {
          legend: { labels: { color: "#E2E8F0", boxWidth: 12 } },
        },
        scales: {
          x: {
            ticks: { color: CHART_DEFAULTS.tickColor },
            grid: { color: CHART_DEFAULTS.gridColor },
          },
          y: {
            beginAtZero: true,
            ticks: { color: CHART_DEFAULTS.tickColor },
            grid: { color: CHART_DEFAULTS.gridColor },
            title: yTitle ? { display: true, text: yTitle, color: CHART_DEFAULTS.tickColor } : undefined,
          },
        },
      };
    }

    updateAnalytics(selectedRun, allRuns) {
      if (!selectedRun) return;

      // 1. Meals per philosopher for selectedRun
      const perPhil = selectedRun.per_philosopher || [];
      const labels1 = perPhil.map((p) => `P${p.id}`);
      const mealVals = perPhil.map((p) => p.meals);
      const minVal = selectedRun.min_meals;
      const maxVal = selectedRun.max_meals;
      const barColors = mealVals.map((v) => {
        if (v === minVal && minVal !== maxVal) return CHART_DEFAULTS.amber;
        if (v === maxVal && minVal !== maxVal) return CHART_DEFAULTS.green;
        return selectedRun.algo === "chandy_misra" ? CHART_DEFAULTS.violet : CHART_DEFAULTS.cyan;
      });

      this._renderChart("chart-ana-meals", {
        type: "bar",
        data: {
          labels: labels1,
          datasets: [{
            label: "Meals Completed",
            data: mealVals,
            backgroundColor: barColors,
            borderRadius: 3,
          }],
        },
        options: this._baseOptions("Meals"),
      });

      // Charts 2..6 across recent runs (chronological order, up to 12)
      const recent = [...(allRuns || [selectedRun])].slice(0, 12).reverse();
      const runLabels = recent.map((r, i) => `#${i + 1} ${r.algo === "chandy_misra" ? "CM" : "RH"} N=${r.num_philosophers}`);
      const runColors = recent.map((r) => (r.algo === "chandy_misra" ? CHART_DEFAULTS.violet : CHART_DEFAULTS.cyan));

      this._renderChart("chart-ana-avg-wait", {
        type: "bar",
        data: {
          labels: runLabels,
          datasets: [{ label: "Mean Wait (ms)", data: recent.map((r) => r.mean_wait_ms), backgroundColor: runColors }],
        },
        options: this._baseOptions("ms"),
      });

      this._renderChart("chart-ana-max-wait", {
        type: "bar",
        data: {
          labels: runLabels,
          datasets: [{ label: "Max Wait (ms)", data: recent.map((r) => r.max_wait_ms), backgroundColor: CHART_DEFAULTS.amber }],
        },
        options: this._baseOptions("ms"),
      });

      const jainOpts = this._baseOptions("Index (0–1)");
      jainOpts.scales.y.beginAtZero = false;
      jainOpts.scales.y.suggestedMin = 0.5;
      jainOpts.scales.y.suggestedMax = 1.01;
      this._renderChart("chart-ana-jain", {
        type: "line",
        data: {
          labels: runLabels,
          datasets: [{
            label: "Jain's Fairness Index",
            data: recent.map((r) => r.jains_fairness_index),
            borderColor: CHART_DEFAULTS.green,
            backgroundColor: "rgba(16, 185, 129, 0.2)",
            tension: 0.2,
            fill: true,
          }],
        },
        options: jainOpts,
      });

      this._renderChart("chart-ana-throughput", {
        type: "bar",
        data: {
          labels: runLabels,
          datasets: [{ label: "Throughput (meals/s)", data: recent.map((r) => r.throughput_meals_per_sec), backgroundColor: runColors }],
        },
        options: this._baseOptions("meals/s"),
      });

      this._renderChart("chart-ana-ratio", {
        type: "bar",
        data: {
          labels: runLabels,
          datasets: [{
            label: "Max / Min Meal Ratio",
            data: recent.map((r) => (r.ratio_valid ? r.max_min_ratio : 0)),
            backgroundColor: recent.map((r) => (r.max_min_ratio > 1.5 ? CHART_DEFAULTS.red : CHART_DEFAULTS.green)),
          }],
        },
        options: this._baseOptions("Ratio"),
      });

      // Chart 7: Aggregate Strategy A vs Strategy B from all executed runs
      const rhRuns = (allRuns || []).filter((r) => r.algo === "hierarchy");
      const cmRuns = (allRuns || []).filter((r) => r.algo === "chandy_misra");
      const avgOf = (arr, key) => (arr.length ? arr.reduce((a, b) => a + (Number(b[key]) || 0), 0) / arr.length : 0);

      this._renderChart("chart-ana-ab", {
        type: "bar",
        data: {
          labels: ["Mean Wait (ms)", "Max Wait (ms)", "Max/Min Ratio", "Jain Index (×10)"],
          datasets: [
            {
              label: `Strategy A: Hierarchy (${rhRuns.length} runs)`,
              data: [
                avgOf(rhRuns, "mean_wait_ms"),
                avgOf(rhRuns, "max_wait_ms"),
                avgOf(rhRuns, "max_min_ratio"),
                avgOf(rhRuns, "jains_fairness_index") * 10,
              ],
              backgroundColor: CHART_DEFAULTS.cyan,
            },
            {
              label: `Strategy B: Chandy-Misra (${cmRuns.length} runs)`,
              data: [
                avgOf(cmRuns, "mean_wait_ms"),
                avgOf(cmRuns, "max_wait_ms"),
                avgOf(cmRuns, "max_min_ratio"),
                avgOf(cmRuns, "jains_fairness_index") * 10,
              ],
              backgroundColor: CHART_DEFAULTS.violet,
            },
          ],
        },
        options: this._baseOptions("Measured Value"),
      });
    }

    updateComparison(cmp) {
      if (!cmp || !cmp.hierarchy || !cmp.chandy_misra) return;
      const rh = cmp.hierarchy;
      const cm = cmp.chandy_misra;

      this._renderChart("chart-cmp-summary", {
        type: "bar",
        data: {
          labels: ["Throughput (k meals/s)", "Mean Wait (ms)", "Max Wait (ms)", "Max/Min Ratio", "Jain (×10)"],
          datasets: [
            {
              label: "Resource Hierarchy",
              data: [
                rh.throughput_meals_per_sec / 1000,
                rh.mean_wait_ms,
                rh.max_wait_ms,
                rh.max_min_ratio,
                rh.jains_fairness_index * 10,
              ],
              backgroundColor: CHART_DEFAULTS.cyan,
            },
            {
              label: "Chandy-Misra",
              data: [
                cm.throughput_meals_per_sec / 1000,
                cm.mean_wait_ms,
                cm.max_wait_ms,
                cm.max_min_ratio,
                cm.jains_fairness_index * 10,
              ],
              backgroundColor: CHART_DEFAULTS.violet,
            },
          ],
        },
        options: this._baseOptions("Value"),
      });

      const labels = (rh.per_philosopher || []).map((p) => `P${p.id}`);
      this._renderChart("chart-cmp-dist", {
        type: "line",
        data: {
          labels,
          datasets: [
            {
              label: "Resource Hierarchy (last repeat)",
              data: (rh.per_philosopher || []).map((p) => p.meals),
              borderColor: CHART_DEFAULTS.cyan,
              backgroundColor: CHART_DEFAULTS.cyanFill,
              tension: 0.15,
            },
            {
              label: "Chandy-Misra (last repeat)",
              data: (cm.per_philosopher || []).map((p) => p.meals),
              borderColor: CHART_DEFAULTS.violet,
              backgroundColor: CHART_DEFAULTS.violetFill,
              tension: 0.15,
            },
          ],
        },
        options: this._baseOptions("Meals per Philosopher"),
      });
    }
  }

  window.ChartsManager = ChartsManager;
})();
