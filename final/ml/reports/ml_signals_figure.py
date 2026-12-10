"""Report figure: elbow angle and biceps EMG for one recorded session, with the
sleeve's decision and the ML model's prediction on each rep.
The ML prediction is leave-one-session-out: the model never saw this session."""
import sys
from pathlib import Path
import numpy as np, pandas as pd
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from rsml.mobile import FEATURES, make_model
from rsml.real_data import load_session

SRC = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("data/recordings")
SESSION, T0, T1 = "sess08", 100.0, 176.0
OUT = Path(__file__).with_name("ml_on_signals_session8.png")

df = pd.read_pickle(Path(__file__).resolve().parents[1] / "models_mobile/dataset.pkl")
tr, te = df[df.subject != SESSION], df[df.subject == SESSION].copy()
m = make_model().fit(tr[FEATURES].to_numpy(np.float32), tr.label)
te["ml"] = m.predict(te[FEATURES].to_numpy(np.float32))
agree_all = (te.ml == te.label).mean()
folder = next(p.parent for p in SRC.rglob("session.json") if p.parent.name.startswith(SESSION[4:] + " "))
s = load_session(folder)["samples"]
s = s[(s.time_s >= T0) & (s.time_s <= T1)]
reps = te[(te.event_t >= T0) & (te.event_t <= T1)]

INK, MUTED, GRID = "#191919", "#666666", "#e6e6e6"
CLS = {  # fixed categorical order; text labels carry identity too
    "clean": ("#00b894", "o", "Clean"),
    "form_flagged": ("#f2a600", "s", "Form"),
    "low_biceps": ("#ee7fac", "D", "Low biceps"),
    "partial_range": ("#6a4ce2", "^", "Partial"),
}
plt.rcParams.update({"font.family": "DejaVu Sans", "font.size": 9, "axes.edgecolor": GRID,
                     "axes.labelcolor": MUTED, "xtick.color": MUTED, "ytick.color": MUTED})
fig, (a1, a2, a3) = plt.subplots(3, 1, figsize=(9, 5.6), sharex=True,
                                 gridspec_kw={"height_ratios": [3, 2.2, 1.6], "hspace": 0.12})
for ax in (a1, a2, a3):
    ax.grid(axis="y", color=GRID, lw=0.6); ax.set_axisbelow(True)
    for sp in ("top", "right"): ax.spines[sp].set_visible(False)
    for _, r in reps.iterrows():
        if r.ml != r.label:
            ax.axvspan(r.event_t - 2.2, r.event_t + 1.2, color="#dc3c3d", alpha=0.08, lw=0)
        ax.axvline(r.event_t, color="#bdbdbd", lw=0.6, zorder=0)

a1.plot(s.time_s, s.angle_deg, color="#257de0", lw=1.6)
a1.set_ylabel("Elbow angle (°)")
a2.plot(s.time_s, s.emg, color="#f47230", lw=1.2)
a2.set_ylabel("Biceps EMG\n(% of max)")

a3.set_ylim(-0.6, 1.6); a3.set_yticks([1, 0]); a3.set_yticklabels(["Sleeve", "ML"], color=INK)
a3.grid(False)
for _, r in reps.iterrows():
    for y, lab in ((1, r.label), (0, r.ml)):
        c, mk, name = CLS[lab]
        a3.scatter(r.event_t, y, s=46, marker=mk, color=c, edgecolor="white", lw=1.2, zorder=3)
        a3.annotate(name, (r.event_t, y), xytext=(0, -11 if y == 0 else 9), textcoords="offset points",
                    ha="center", fontsize=7, color=INK)
a3.set_xlabel("Time in session (s)")
a3.set_xlim(T0, T1)

fig.suptitle("Session 8 (76 s of 240 s): elbow angle, biceps EMG and each rep's label from the sleeve and the ML model",
             x=0.01, ha="left", fontsize=10.5, color=INK)
fig.text(0.01, 0.005, f"ML labels are leave-one-session-out: the model was trained on the other 7 sessions, never this one.\n"
         f"Shaded = sleeve and ML disagree. Agreement over all {len(te)} reps in this session: {agree_all:.0%}. "
         f"Each grey line is the moment the sleeve decided the rep.",
         fontsize=7.5, color=MUTED, ha="left")
fig.subplots_adjust(left=0.1, right=0.98, top=0.92, bottom=0.14)
fig.savefig(OUT, dpi=220)
print(OUT, len(reps), "reps shown", f"agree {agree_all:.3f}")
