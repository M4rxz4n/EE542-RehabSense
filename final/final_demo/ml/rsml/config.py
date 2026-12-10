"""
RehabSense ML - shared constants.

Every number here is copied from Firmware Design v2.0 / PRD v1.5 so that the
ML layer and the firmware agree about what a repetition is. If the team changes
a default over BLE (SET_CONFIG, TLV tags 0x01-0x0C), change it here too, or
pass the session's real config into the feature extractor.
"""

# ---- Sampling -------------------------------------------------------------
# The firmware's analysis task runs at 50 Hz (Firmware 3.1). The host receives
# feature frames at 20 Hz and raw IMU at 100 Hz. We resample everything to one
# 50 Hz grid per repetition so features are computed the same way the
# analysis task sees the world - which is what makes on-device porting possible.
FS = 50.0  # Hz, ML analysis grid

# ---- Repetition parameters (Firmware 7.3, TLV 0x01..0x09) -----------------
TARGET_ANGLE = 110.0      # deg, therapist-set
PEAK_FRACTION = 0.80      # "target reached" = 80% of target
START_ANGLE = 15.0        # deg
FINISH_ANGLE = 10.0       # deg
HOLD_VEL_THRESH = 15.0    # deg/s
TEMPO_MIN = 1.5           # s, start->finish threshold
TEMPO_MAX = 3.5           # s

# ---- Compensation thresholds (Firmware 6, TLV 0x0A) ------------------------
SHOULDER_DEG = 20.0       # upper-arm deviation from calibration pose
TRUNK_DEG = 10.0          # common-mode rotation of both IMUs
SWING_DPS = 30.0          # upper-arm angular velocity ...
SWING_MS = 200.0          # ... sustained this long
JOLT_G = 2.5              # acceleration spike

# ---- Grading deductions (Firmware 8, TLV 0x0C) ----------------------------
DEDUCT_SHOULDER = 20.0
DEDUCT_TRUNK = 15.0
DEDUCT_SWING = 15.0

# ---- Labels ----------------------------------------------------------------
# One label per repetition = "what was the main thing about this rep?"
# Ordered roughly from good to bad. These are the classes volunteers stage
# deliberately during data collection (see guide, Step 3).
CLASSES = [
    "clean",           # target muscle did the work, full range, good tempo
    "shoulder_hike",   # shoulder elevation compensation
    "trunk_lean",      # whole-trunk lean carries the arm
    "momentum",        # swung up using momentum, biceps under-used
    "partial_range",   # stopped well short of target
    "jerky",           # several pushes / stalls (poor smoothness)
]
CLASS_TO_ID = {c: i for i, c in enumerate(CLASSES)}

# Columns of the 50 Hz per-repetition window the host builds (see guide Step 2)
SIGNALS = [
    "t",              # s, device clock, from frame t_us
    "angle_deg",      # elbow angle        <- features frame (0x03)
    "env",            # biceps envelope, 0..1 of MVC   <- features frame
    "mdf_hz",         # median frequency   <- features frame (0 when inactive)
    "upper_dev_deg",  # upper-arm deviation from calib pose <- features frame
    "trunk_cm_deg",   # common-mode tilt of both IMUs  <- host, from raw IMU (0x02)
    "upper_gyro_dps", # |gyro| upper arm   <- raw IMU
    "fore_gyro_dps",  # |gyro| forearm     <- raw IMU
    "acc_max_g",      # max |acc| of both IMUs <- raw IMU
]
