"""A stand-in for RammpUI on the test X display: four coloured quadrants, a marker where the
pointer goes down, and every press / drag / release logged with its pixel position."""
import sys, tkinter as tk
W, H = int(sys.argv[1]), int(sys.argv[2])
root = tk.Tk(); root.overrideredirect(True); root.geometry(f"{W}x{H}+0+0")
c = tk.Canvas(root, width=W, height=H, highlightthickness=0); c.pack()
for (x0, y0, col) in ((0, 0, "#d00000"), (W // 2, 0, "#00b000"), (0, H // 2, "#0000d0"), (W // 2, H // 2, "#e0e000")):
    c.create_rectangle(x0, y0, x0 + W // 2, y0 + H // 2, fill=col, outline="")
mark = c.create_rectangle(-100, -100, -60, -60, fill="white", outline="")
def ev(kind):
    def f(e):
        print(f"{kind} {e.x} {e.y}", flush=True)
        if kind == "press": c.coords(mark, e.x - 30, e.y - 30, e.x + 30, e.y + 30)
    return f
c.bind("<ButtonPress-1>", ev("press")); c.bind("<B1-Motion>", ev("drag")); c.bind("<ButtonRelease-1>", ev("release"))
c.bind("<Button-4>", ev("wheel-up")); c.bind("<Button-5>", ev("wheel-down"))  # X11's wheel: buttons 4 and 5
print("ready", flush=True)
root.mainloop()
