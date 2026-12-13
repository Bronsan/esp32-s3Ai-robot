# Run the official esp-sr movemodel.py under python -I.
# Usage: python -I tools/gen_srmodels.py <sdkconfig> <esp-sr-root> <build-dir>
# The downloaded esp-sr tree is data: its model directory is added to sys.path
# only for movemodel.py's own `pack_model` import.
import os
import runpy
import sys

if len(sys.argv) != 4:
    raise SystemExit("usage: gen_srmodels.py <sdkconfig> <esp-sr-root> <build-dir>")

sdkconfig, root, build = sys.argv[1:4]
model_dir = os.path.join(root, "model")
if not os.path.isfile(os.path.join(model_dir, "movemodel.py")):
    raise SystemExit("movemodel.py not found under " + model_dir)

sys.path.insert(0, model_dir)
sys.argv = ["movemodel.py", "-d1", sdkconfig, "-d2", root, "-d3", build]
runpy.run_path(os.path.join(model_dir, "movemodel.py"), run_name="__main__")
