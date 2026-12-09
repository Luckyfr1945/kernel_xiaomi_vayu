/**
 * Ki-Kernel Settings WebUI Controller
 * Native JavaScript Bridge for KernelSU WebView
 * Clean, Daemon-free, Ultra-Responsive UI
 */

// Micro-haptic feedback helper for native feel
function haptic(ms = 12) {
  try {
    if (typeof navigator !== "undefined" && navigator.vibrate) {
      navigator.vibrate(ms);
    }
  } catch (_) {}
}

let callbackCounter = 0;
function getUniqueCallbackName(prefix) {
  return `${prefix}_cb_${Date.now()}_${callbackCounter++}`;
}

// Execute Shell Command via KernelSU Bridge
function exec(command, options = {}) {
  if (typeof ksu === "undefined") {
    console.log("[Dev Mode] Shell Exec:", command);
    if (command.includes("KI_CHARGE_CHECK=1")) {
      return Promise.resolve({ errno: 0, stdout: "SUPPORTED=1\nENABLED=0\nSTATUS=Off\n", stderr: "" });
    }
    if (command.includes("KI_ABOUT_CHECK=1")) {
      return Promise.resolve({ errno: 0, stdout: "KERNEL=Preview only\nSUSFS=Preview only\nNOMOUNT=Preview only\nDROIDSPACE=Preview only\n", stderr: "" });
    }
    if (command.includes("uname -r") || command.includes("IS_KI=")) {
      return Promise.resolve({
        errno: 0,
        stdout: `IS_KI=1\nKERNEL=5.10.198-Ki-Kernel-v2.5\nMODEL=POCO X3 Pro (vayu)\nBATT=82\nTEMP=325\nPROF=1\nHAS_MGLRU=1\nRAW_MGLRU=1\nHAS_BYPASS=1\nVAL_BYPASS=0\nHAS_FC=1\nVAL_FC=1\nHAS_SCREENOFF=1\nVAL_SCREENOFF=0\nHAS_WAKELOCK=1\nVAL_WAKELOCK=0\nHAS_DYNSYNC=1\nVAL_DYNSYNC=1\nHAS_THERMAL=1\nVAL_THERMAL=1\nVAL_SWAP=130\nVAL_TCP=bbr\nAVAIL_TCP=bbr3 bbr westwood cubic reno\n`,
        stderr: ""
      });
    }
    if (command.includes("/sys/class/power_supply/battery/capacity")) {
      return Promise.resolve({
        errno: 0,
        stdout: `82\n325\n1\n`,
        stderr: ""
      });
    }
    return Promise.resolve({ errno: 0, stdout: "", stderr: "" });
  }

  return new Promise((resolve, reject) => {
    const callbackFuncName = getUniqueCallbackName("exec");
    window[callbackFuncName] = (errno, stdout, stderr) => {
      resolve({ errno, stdout, stderr });
      delete window[callbackFuncName];
    };

    try {
      ksu.exec(command, JSON.stringify(options), callbackFuncName);
    } catch (error) {
      delete window[callbackFuncName];
      reject(error);
    }
  });
}

// Minimalist Toast notification helper
let toastTimeout = null;
function showToast(message, isError = false) {
  if (typeof ksu !== "undefined" && ksu.toast) {
    ksu.toast(message);
  }
  
  const toastEl = document.getElementById("toast");
  const toastText = document.getElementById("toast-text");
  if (toastEl && toastText) {
    toastText.textContent = message;
    toastEl.classList.toggle("toast-error", !!isError);
    toastEl.classList.add("show");
    
    if (toastTimeout) clearTimeout(toastTimeout);
    toastTimeout = setTimeout(() => {
      toastEl.classList.remove("show");
    }, 2200);
  }
}

// Header Telemetry Elements
const elUnsupportedModal = document.getElementById("unsupported-modal");
const elModalKernelVer = document.getElementById("modal-kernel-ver");

const elCurProfile = document.getElementById("cur-profile");
const elCurBattery = document.getElementById("cur-battery");
const elCurTemp = document.getElementById("cur-temp");
const elDeviceModel = document.getElementById("device-model");

// Profiles
const cardProf0 = document.getElementById("card-prof-0");
const cardProf1 = document.getElementById("card-prof-1");
const cardProf2 = document.getElementById("card-prof-2");

// Kernel Feature Rows
const rowMglru = document.getElementById("row-mglru");
const badgeMglru = document.getElementById("badge-mglru");
const mglruBtns = [
  document.getElementById("btn-mglru-0"),
  document.getElementById("btn-mglru-1"),
  document.getElementById("btn-mglru-7")
];
let currentMglruMode = 1;

const rowSwappiness = document.getElementById("row-swappiness");
const badgeSwappiness = document.getElementById("badge-swappiness");

const rowBypass = document.getElementById("row-bypass");
const toggleBypass = document.getElementById("toggle-bypass");
const badgeBypass = document.getElementById("badge-bypass");

const rowFastCharge = document.getElementById("row-fastcharge");
const toggleFastCharge = document.getElementById("toggle-fastcharge");
const badgeFastCharge = document.getElementById("badge-fastcharge");

const rowScreenOff = document.getElementById("row-screenoff");
const toggleScreenOff = document.getElementById("toggle-screenoff");
const badgeScreenOff = document.getElementById("badge-screenoff");

const rowWakelock = document.getElementById("row-wakelock");
const toggleWakelock = document.getElementById("toggle-wakelock");
const badgeWakelock = document.getElementById("badge-wakelock");

const rowDynFsync = document.getElementById("row-dynfsync");
const toggleDynFsync = document.getElementById("toggle-dynfsync");
const badgeDynFsync = document.getElementById("badge-dynfsync");

const rowThermal = document.getElementById("row-thermal");
const toggleThermal = document.getElementById("toggle-thermal");
const badgeThermal = document.getElementById("badge-thermal");

const rowTcp = document.getElementById("row-tcp");
const selectTcp = document.getElementById("select-tcp");
const badgeTcp = document.getElementById("badge-tcp");

const rowWifiLl = document.getElementById("row-wifi-ll");
const selectWifiLl = document.getElementById("select-wifi-ll");
const badgeWifiLl = document.getElementById("badge-wifi-ll");

const btnApply = document.getElementById("btn-apply");

let currentProfile = 1;
let isKiKernelActive = true;

// Interaction tracking to prevent background telemetry stutter
let isUserInteracting = false;
let interactTimer = null;
function flagUserInteraction() {
  isUserInteracting = true;
  if (interactTimer) clearTimeout(interactTimer);
  interactTimer = setTimeout(() => {
    isUserInteracting = false;
  }, 1000);
}

document.addEventListener("touchstart", flagUserInteraction, { passive: true });
document.addEventListener("touchmove", flagUserInteraction, { passive: true });
document.addEventListener("pointerdown", flagUserInteraction, { passive: true });

// Helper to configure feature row support
function updateFeatureRow(row, input, badge, isSupported, isEnabled, labelOn, labelOff) {
  if (!row) return;
  if (!isSupported) {
    row.classList.add("is-unsupported");
    if (input) input.disabled = true;
    if (badge) {
      badge.textContent = "Unsupported";
      badge.classList.add("is-unsupported");
      badge.classList.remove("is-off");
    }
  } else {
    row.classList.remove("is-unsupported");
    if (input) {
      input.disabled = false;
      input.checked = isEnabled;
    }
    if (badge) {
      badge.classList.remove("is-unsupported");
      badge.textContent = isEnabled ? labelOn : labelOff;
      badge.classList.toggle("is-off", !isEnabled);
    }
  }
}

// Update Active Profile UI
function setActiveProfileUI(profileId) {
  currentProfile = parseInt(profileId, 10);
  [cardProf0, cardProf1, cardProf2].forEach(card => {
    if (card) {
      card.classList.remove("active");
      card.setAttribute("aria-pressed", "false");
    }
  });

  if (currentProfile === 0) {
    cardProf0?.classList.add("active");
    cardProf0?.setAttribute("aria-pressed", "true");
    if (elCurProfile) {
      elCurProfile.textContent = "BATTERY";
      elCurProfile.style.color = "var(--c-battery)";
    }
  } else if (currentProfile === 2) {
    cardProf2?.classList.add("active");
    cardProf2?.setAttribute("aria-pressed", "true");
    if (elCurProfile) {
      elCurProfile.textContent = "TURBO";
      elCurProfile.style.color = "var(--c-turbo)";
    }
  } else {
    cardProf1?.classList.add("active");
    cardProf1?.setAttribute("aria-pressed", "true");
    if (elCurProfile) {
      elCurProfile.textContent = "BALANCED";
      elCurProfile.style.color = "var(--c-balanced)";
    }
  }
}

// Instant Optimistic Profile Switcher
async function setProfileInstant(profileId) {
  if (!isKiKernelActive) return;
  const id = parseInt(profileId, 10);
  haptic(15);

  // Instant visual update (0ms latency feedback)
  setActiveProfileUI(id);
  const names = ["Battery Saver", "Balanced", "Turbo Gaming"];
  showToast(`Switched to ${names[id]} profile`);

  try {
    await exec(`
      echo ${id} > /proc/ki_profile 2>/dev/null
      echo ${id} > /sys/kernel/ki_profile/mode 2>/dev/null
      CONF="/sdcard/ki_optimizer.conf"
      [ ! -f "$CONF" ] && CONF="/sdcard/ki_settings.conf"
      if [ -f "$CONF" ]; then
        sed -i -E "s/^KI_PROFILE=.*/KI_PROFILE=${id}/" "$CONF" 2>/dev/null
      fi
    `);
  } catch (err) {
    console.error("setProfileInstant error:", err);
    showToast("Failed to switch profile", true);
  }
}

// Update MGLRU Segmented UI
function setMglruUI(mode, isSupported = true) {
  currentMglruMode = parseInt(mode, 10);
  if (!isSupported) {
    rowMglru?.classList.add("is-unsupported");
    mglruBtns.forEach(btn => { if (btn) btn.disabled = true; });
    if (badgeMglru) {
      badgeMglru.textContent = "Unsupported";
      badgeMglru.classList.add("is-unsupported");
    }
    return;
  }

  rowMglru?.classList.remove("is-unsupported");
  mglruBtns.forEach(btn => {
    if (btn) {
      btn.disabled = false;
      const bMode = parseInt(btn.dataset.mode, 10);
      btn.classList.toggle("active", bMode === currentMglruMode);
    }
  });

  if (badgeMglru) {
    badgeMglru.classList.remove("is-unsupported");
    if (currentMglruMode === 7 || currentMglruMode === 3) {
      badgeMglru.textContent = "Aggressive";
      badgeMglru.classList.remove("is-off");
    } else if (currentMglruMode === 1) {
      badgeMglru.textContent = "Standard";
      badgeMglru.classList.remove("is-off");
    } else {
      badgeMglru.textContent = "Disabled";
      badgeMglru.classList.add("is-off");
    }
  }
}

// Dynamic TCP Algorithm Population
function populateTcpOptions(availRaw, curTcp) {
  if (!selectTcp) return;

  let algos = [];
  if (availRaw && availRaw.trim()) {
    algos = availRaw.trim().split(/\s+/).filter(Boolean);
  }

  // Fallback defaults if sysfs query is empty
  if (algos.length === 0) {
    algos = ["bbr3", "bbr", "westwood", "cubic", "reno"];
  }

  if (curTcp && !algos.includes(curTcp)) {
    algos.unshift(curTcp);
  }

  const formatLabel = (name) => {
    switch (name) {
      case "bbr3": return "bbr3 (Google BBRv3)";
      case "bbr": return "bbr (Google BBRv1)";
      case "westwood-sub": return "westwood-sub (Loss-Tolerant)";
      case "westwood": return "westwood (Loss-Tolerant)";
      case "cubic": return "cubic (Standard Linux)";
      case "reno": return "reno (Traditional)";
      case "bic": return "bic";
      case "htcp": return "htcp";
      default: return name;
    }
  };

  selectTcp.innerHTML = "";
  algos.forEach(algo => {
    const opt = document.createElement("option");
    opt.value = algo;
    opt.textContent = formatLabel(algo);
    if (algo === curTcp) {
      opt.selected = true;
    }
    selectTcp.appendChild(opt);
  });

  const activeTcp = curTcp || algos[0];
  selectTcp.value = activeTcp;
  if (badgeTcp) {
    badgeTcp.textContent = activeTcp;
    badgeTcp.classList.remove("is-unsupported");
    badgeTcp.classList.remove("is-off");
  }
}

// Live Battery & Temp Telemetry (Adaptive & Non-blocking)
async function updateTelemetry() {
  if (!isKiKernelActive || isUserInteracting) return;
  try {
    const { stdout } = await exec(`
      cat /sys/class/power_supply/battery/capacity 2>/dev/null || echo ""
      cat /sys/class/power_supply/battery/temp 2>/dev/null || echo ""
      cat /sys/kernel/ki_profile/mode 2>/dev/null || cut -d' ' -f1 /proc/ki_profile 2>/dev/null || echo ""
    `);
    const lines = stdout.trim().split("\n");
    if (lines[0] && elCurBattery) {
      elCurBattery.textContent = `${lines[0].trim()}%`;
    }
    if (lines[1] && elCurTemp) {
      const rawTemp = parseInt(lines[1].trim(), 10);
      if (!isNaN(rawTemp)) {
        const cel = rawTemp / 10;
        elCurTemp.textContent = `${cel.toFixed(1)}°C`;
        if (cel >= 43) {
          elCurTemp.style.color = "var(--danger)";
        } else if (cel >= 38) {
          elCurTemp.style.color = "var(--c-turbo)";
        } else {
          elCurTemp.style.color = "var(--text)";
        }
      }
    }
    if (lines[2]) {
      const liveProf = parseInt(lines[2].trim(), 10);
      if (!isNaN(liveProf) && liveProf !== currentProfile) {
        setActiveProfileUI(liveProf);
      }
    }
  } catch (err) {
    console.warn("updateTelemetry failed:", err);
  }
}

// Fetch Full Initial State from Device
async function refreshState() {
  try {
    const { stdout } = await exec(`
      KERNEL="$(uname -r)"
      IS_KI=0
      if echo "$KERNEL" | grep -qi "ki-kernel" || [ -f /proc/ki_profile ] || [ -d /sys/kernel/ki_profile ]; then
        IS_KI=1
      fi

      MODEL="$(getprop ro.product.model 2>/dev/null || echo 'POCO F4')"
      BATT="$(cat /sys/class/power_supply/battery/capacity 2>/dev/null || echo '--')"
      TEMP="$(cat /sys/class/power_supply/battery/temp 2>/dev/null || echo '--')"
      
      PROF="$(cat /sys/kernel/ki_profile/mode 2>/dev/null || cut -d' ' -f1 /proc/ki_profile 2>/dev/null || echo '1')"

      # Check feature availability
      HAS_MGLRU=0
      RAW_MGLRU="0"
      if [ -f /sys/kernel/mm/lru_gen/enabled ] || [ -f /proc/mglru ]; then
        HAS_MGLRU=1
        RAW_MGLRU="$(cat /sys/kernel/mm/lru_gen/enabled 2>/dev/null || cat /proc/mglru 2>/dev/null || echo '0')"
      fi

      HAS_BYPASS=0
      VAL_BYPASS=0
      if [ -f /proc/bypass_charging ] || [ -f /sys/class/power_supply/battery/bypass_charging ]; then
        HAS_BYPASS=1
        VAL_BYPASS="$(cat /proc/bypass_charging 2>/dev/null || cat /sys/class/power_supply/battery/bypass_charging 2>/dev/null || echo '0')"
      fi

      HAS_FC=0
      VAL_FC=0
      if [ -f /sys/kernel/fast_charge/force_fast_charge ] || [ -f /sys/kernel/fast_charge/screen_on_fast_charge ]; then
        HAS_FC=1
        VAL_FC="$(cat /sys/kernel/fast_charge/force_fast_charge 2>/dev/null || echo '0')"
      fi

      HAS_SCREENOFF=0
      VAL_SCREENOFF=0
      if [ -f /sys/kernel/ki_profile/screen_off_battery ]; then
        HAS_SCREENOFF=1
        VAL_SCREENOFF="$(cat /sys/kernel/ki_profile/screen_off_battery 2>/dev/null || echo '0')"
      fi

      HAS_WAKELOCK=0
      VAL_WAKELOCK=0
      if [ -f /sys/kernel/wakelock_blocker/enabled ] || [ -f /sys/devices/virtual/misc/boeffla_wakelock_blocker/wakelock_blocker ]; then
        HAS_WAKELOCK=1
        VAL_WAKELOCK="$(cat /sys/kernel/wakelock_blocker/enabled 2>/dev/null || cat /sys/devices/virtual/misc/boeffla_wakelock_blocker/wakelock_blocker 2>/dev/null || echo '0')"
      fi

      HAS_DYNSYNC=0
      VAL_DYNSYNC=0
      if [ -f /sys/kernel/dyn_fsync/Dyn_fsync_active ] || [ -f /sys/kernel/dyn_fsync/dyn_fsync_active ]; then
        HAS_DYNSYNC=1
        VAL_DYNSYNC="$(cat /sys/kernel/dyn_fsync/Dyn_fsync_active 2>/dev/null || cat /sys/kernel/dyn_fsync/dyn_fsync_active 2>/dev/null || echo '0')"
      fi

      HAS_THERMAL=0
      VAL_THERMAL=1
      if [ -f /sys/kernel/ki_profile/thermal_throttle ]; then
        HAS_THERMAL=1
        VAL_THERMAL="$(cat /sys/kernel/ki_profile/thermal_throttle 2>/dev/null || echo '1')"
      fi

      VAL_SWAP="$(cat /proc/sys/vm/swappiness 2>/dev/null || echo '130')"
      VAL_TCP="$(cat /proc/sys/net/ipv4/tcp_congestion_control 2>/dev/null || echo 'cubic')"
      AVAIL_TCP="$(cat /proc/sys/net/ipv4/tcp_available_congestion_control 2>/dev/null || echo 'bbr3 bbr westwood cubic reno')"

      HAS_WIFILL=0
      VAL_WIFILL=-1
      if [ -f /sys/kernel/ki_profile/wifi_low_latency ]; then
        HAS_WIFILL=1
        VAL_WIFILL="$(cat /sys/kernel/ki_profile/wifi_low_latency 2>/dev/null || echo '-1')"
      fi

      echo "IS_KI=$IS_KI"
      echo "KERNEL=$KERNEL"
      echo "MODEL=$MODEL"
      echo "BATT=$BATT"
      echo "TEMP=$TEMP"
      echo "PROF=$PROF"
      echo "HAS_MGLRU=$HAS_MGLRU"
      echo "RAW_MGLRU=$RAW_MGLRU"
      echo "HAS_BYPASS=$HAS_BYPASS"
      echo "VAL_BYPASS=$VAL_BYPASS"
      echo "HAS_FC=$HAS_FC"
      echo "VAL_FC=$VAL_FC"
      echo "HAS_SCREENOFF=$HAS_SCREENOFF"
      echo "VAL_SCREENOFF=$VAL_SCREENOFF"
      echo "HAS_WAKELOCK=$HAS_WAKELOCK"
      echo "VAL_WAKELOCK=$VAL_WAKELOCK"
      echo "HAS_DYNSYNC=$HAS_DYNSYNC"
      echo "VAL_DYNSYNC=$VAL_DYNSYNC"
      echo "HAS_THERMAL=$HAS_THERMAL"
      echo "VAL_THERMAL=$VAL_THERMAL"
      echo "VAL_SWAP=$VAL_SWAP"
      echo "VAL_TCP=$VAL_TCP"
      echo "AVAIL_TCP=$AVAIL_TCP"
      echo "HAS_WIFILL=$HAS_WIFILL"
      echo "VAL_WIFILL=$VAL_WIFILL"
    `);

    const props = {};
    stdout.trim().split("\n").forEach(line => {
      const idx = line.indexOf("=");
      if (idx > -1) {
        props[line.substring(0, idx).trim()] = line.substring(idx + 1).trim();
      }
    });

    if (props["IS_KI"] === "0") {
      isKiKernelActive = false;
      if (elUnsupportedModal) {
        elUnsupportedModal.classList.remove("hidden");
        if (elModalKernelVer) elModalKernelVer.textContent = props["KERNEL"] || "Unknown";
      }
      return;
    }

    if (elDeviceModel && props["MODEL"]) elDeviceModel.textContent = props["MODEL"];
    if (elCurBattery && props["BATT"]) elCurBattery.textContent = `${props["BATT"]}%`;
    if (elCurTemp && props["TEMP"] && props["TEMP"] !== "--") {
      const t = parseInt(props["TEMP"], 10);
      if (!isNaN(t)) {
        const cel = t / 10;
        elCurTemp.textContent = `${cel.toFixed(1)}°C`;
        if (cel >= 43) {
          elCurTemp.style.color = "var(--danger)";
        } else if (cel >= 38) {
          elCurTemp.style.color = "var(--c-turbo)";
        } else {
          elCurTemp.style.color = "var(--text)";
        }
      }
    }

    setActiveProfileUI(props["PROF"] || 1);

    if (props["HAS_MGLRU"] === "1") {
      let mMode = 0;
      const raw = (props["RAW_MGLRU"] || "0").trim();
      const hexVal = parseInt(raw, 16);
      if (hexVal >= 3 || raw.includes("7") || raw.includes("3") || raw.includes("0x0007") || raw.includes("0x0003")) {
        mMode = 7;
      } else if (hexVal === 1 || raw.includes("1") || raw.includes("0x0001")) {
        mMode = 1;
      }
      setMglruUI(mMode, true);
    } else {
      setMglruUI(0, false);
    }

    updateFeatureRow(rowBypass, toggleBypass, badgeBypass, props["HAS_BYPASS"] === "1", props["VAL_BYPASS"] === "1", "Active", "Off");
    updateFeatureRow(rowFastCharge, toggleFastCharge, badgeFastCharge, props["HAS_FC"] === "1", props["VAL_FC"] === "1", "Active", "Off");
    updateFeatureRow(rowScreenOff, toggleScreenOff, badgeScreenOff, props["HAS_SCREENOFF"] === "1", props["VAL_SCREENOFF"] === "1", "Active", "Off");
    updateFeatureRow(rowWakelock, toggleWakelock, badgeWakelock, props["HAS_WAKELOCK"] === "1", props["VAL_WAKELOCK"] === "1", "Active", "Off");
    updateFeatureRow(rowDynFsync, toggleDynFsync, badgeDynFsync, props["HAS_DYNSYNC"] === "1", props["VAL_DYNSYNC"] === "1", "Active", "Off");
    updateFeatureRow(rowThermal, toggleThermal, badgeThermal, props["HAS_THERMAL"] === "1", props["VAL_THERMAL"] === "1", "Active", "Bypass");

    if (badgeSwappiness && props["VAL_SWAP"]) {
      badgeSwappiness.textContent = `Default (${props["VAL_SWAP"]})`;
    }

    // Dynamic TCP population & detection
    populateTcpOptions(props["AVAIL_TCP"], props["VAL_TCP"]);

    if (rowWifiLl && selectWifiLl && badgeWifiLl) {
      const hasWll = props["HAS_WIFILL"] === "1";
      selectWifiLl.disabled = !hasWll;
      rowWifiLl.classList.toggle("is-unsupported", !hasWll);
      if (hasWll) {
        const wllVal = (props["VAL_WIFILL"] || "-1").trim();
        selectWifiLl.value = wllVal;
        badgeWifiLl.textContent = wllVal === "1" ? "Always On" : wllVal === "0" ? "Off" : "Auto";
        badgeWifiLl.classList.remove("is-unsupported");
        badgeWifiLl.classList.toggle("is-off", wllVal === "0");
      } else {
        badgeWifiLl.textContent = "Unsupported";
        badgeWifiLl.classList.add("is-unsupported");
      }
    }
  } catch (err) {
    console.error("refreshState error:", err);
  }
}

// Apply & Persist Kernel Settings
async function applyChanges(silent = false) {
  if (!isKiKernelActive) return;

  const prof = currentProfile;
  const mglru = currentMglruMode;
  const bypass = chargeLimitAutoBypass ? 0 : (toggleBypass?.checked ? 1 : 0);
  const fastcharge = toggleFastCharge?.checked ? 1 : 0;
  const screenoff = toggleScreenOff?.checked ? 1 : 0;
  const wakelock = toggleWakelock?.checked ? 1 : 0;
  const dynfsync = toggleDynFsync?.checked ? 1 : 0;
  const thermal = toggleThermal?.checked ? 1 : 0;
  const tcp = selectTcp ? selectTcp.value : "cubic";
  const wifill = selectWifiLl ? selectWifiLl.value : "-1";

  const script = `
    # 1. Apply Profile
    echo ${prof} > /proc/ki_profile 2>/dev/null
    echo ${prof} > /sys/kernel/ki_profile/mode 2>/dev/null

    # 2. Apply MGLRU
    echo ${mglru} > /proc/mglru 2>/dev/null
    echo ${mglru} > /sys/kernel/mm/lru_gen/enabled 2>/dev/null

    # 3. Apply Bypass Charging
    if [ ! -f /data/adb/ki-charge-limit/held-bypass ]; then
      echo ${bypass} > /proc/bypass_charging 2>/dev/null
      echo ${bypass} > /sys/class/power_supply/battery/bypass_charging 2>/dev/null
    fi

    # 4. Apply Fast Charge
    echo ${fastcharge} > /sys/kernel/fast_charge/force_fast_charge 2>/dev/null
    echo ${fastcharge} > /sys/kernel/fast_charge/screen_on_fast_charge 2>/dev/null

    # 5. Apply Screen-Off Eco
    echo ${screenoff} > /sys/kernel/ki_profile/screen_off_battery 2>/dev/null

    # 6. Apply Wakelock Blocker
    if [ "${wakelock}" = "1" ]; then
      echo 1 > /sys/kernel/wakelock_blocker/enabled 2>/dev/null
      echo 1 > /sys/devices/virtual/misc/boeffla_wakelock_blocker/wakelock_blocker 2>/dev/null
    else
      echo 0 > /sys/kernel/wakelock_blocker/enabled 2>/dev/null
      echo 0 > /sys/devices/virtual/misc/boeffla_wakelock_blocker/wakelock_blocker 2>/dev/null
    fi

    # 7. Apply Dynamic Fsync
    echo ${dynfsync} > /sys/kernel/dyn_fsync/Dyn_fsync_active 2>/dev/null
    echo ${dynfsync} > /sys/kernel/dyn_fsync/dyn_fsync_active 2>/dev/null

    # 8. Apply Thermal Throttle Guard
    if [ "${thermal}" = "0" ]; then
      echo 0 > /sys/kernel/ki_profile/thermal_throttle 2>/dev/null
    else
      echo 1 > /sys/kernel/ki_profile/thermal_throttle 2>/dev/null
    fi

    # 9. Apply TCP Congestion Control
    if [ -n "${tcp}" ]; then
      echo "${tcp}" > /proc/sys/net/ipv4/tcp_congestion_control 2>/dev/null
    fi

    # 9b. Apply Wi-Fi Gaming Low Latency
    if [ -f /sys/kernel/ki_profile/wifi_low_latency ]; then
      echo "${wifill}" > /sys/kernel/ki_profile/wifi_low_latency 2>/dev/null
    fi

    # 10. Persist to configuration file
    for CONF in /sdcard/ki_optimizer.conf /sdcard/ki_settings.conf; do
      if [ -f "$CONF" ]; then
        sed -i -E "s/^KI_PROFILE=.*/KI_PROFILE=${prof}/" "$CONF" 2>/dev/null
        sed -i -E "s/^MGLRU_MODE=.*/MGLRU_MODE=${mglru}/" "$CONF" 2>/dev/null
        sed -i -E "s/^MGLRU_ENABLED=.*/MGLRU_ENABLED=${mglru}/" "$CONF" 2>/dev/null
        sed -i -E "s/^BYPASS_CHARGING=.*/BYPASS_CHARGING=${bypass}/" "$CONF" 2>/dev/null
        sed -i -E "s/^SCREEN_ON_FAST_CHARGE=.*/SCREEN_ON_FAST_CHARGE=${fastcharge}/" "$CONF" 2>/dev/null
        sed -i -E "s/^FORCE_FAST_CHARGE=.*/FORCE_FAST_CHARGE=${fastcharge}/" "$CONF" 2>/dev/null
        sed -i -E "s/^SCREEN_OFF_BATTERY=.*/SCREEN_OFF_BATTERY=${screenoff}/" "$CONF" 2>/dev/null
        sed -i -E "s/^WAKELOCK_BLOCKER=.*/WAKELOCK_BLOCKER=${wakelock}/" "$CONF" 2>/dev/null
        sed -i -E "s/^THERMAL_THROTTLE=.*/THERMAL_THROTTLE=${thermal}/" "$CONF" 2>/dev/null
        sed -i -E "s/^DYNAMIC_FSYNC=.*/DYNAMIC_FSYNC=${dynfsync}/" "$CONF" 2>/dev/null
        sed -i -E "s/^TCP_CONGESTION=.*/TCP_CONGESTION=\\"${tcp}\\"/" "$CONF" 2>/dev/null
        if grep -qE "^WIFI_LOW_LATENCY=" "$CONF"; then
          sed -i -E "s/^WIFI_LOW_LATENCY=.*/WIFI_LOW_LATENCY=${wifill}/" "$CONF" 2>/dev/null
        else
          echo "WIFI_LOW_LATENCY=${wifill}" >> "$CONF" 2>/dev/null
        fi
      fi
    done
  `;

  try {
    await exec(script);
    await refreshChargeLimit();
    if (!silent) {
      const profName = prof === 0 ? "Battery Saver" : prof === 2 ? "Turbo Gaming" : "Balanced";
      showToast(`${profName} profile & tweaks applied`);
    }
  } catch (err) {
    console.error("applyChanges error:", err);
    showToast("Failed to apply settings. Check kernel support", true);
  }
}

// Event Listeners with Immediate Optimistic Feedback
cardProf0?.addEventListener("click", () => {
  setProfileInstant(0);
});

cardProf1?.addEventListener("click", () => {
  setProfileInstant(1);
});

cardProf2?.addEventListener("click", () => {
  setProfileInstant(2);
});

async function setMglruInstant(mode) {
  if (!isKiKernelActive) return;
  haptic(10);
  const modeVal = parseInt(mode, 10);
  setMglruUI(modeVal, true);
  const modeName = modeVal === 7 ? "Aggressive" : modeVal === 1 ? "Standard" : "Disabled";
  showToast(`MGLRU: ${modeName}`);

  try {
    await exec(`
      echo ${modeVal} > /proc/mglru 2>/dev/null
      echo ${modeVal} > /sys/kernel/mm/lru_gen/enabled 2>/dev/null
      for CONF in /sdcard/ki_optimizer.conf /sdcard/ki_settings.conf; do
        if [ -f "$CONF" ]; then
          sed -i -E "s/^MGLRU_MODE=.*/MGLRU_MODE=${modeVal}/" "$CONF" 2>/dev/null
          sed -i -E "s/^MGLRU_ENABLED=.*/MGLRU_ENABLED=${modeVal}/" "$CONF" 2>/dev/null
        fi
      done
    `);
  } catch (err) {
    console.error("setMglruInstant error:", err);
  }
}

mglruBtns.forEach(btn => {
  if (btn) {
    btn.addEventListener("click", () => {
      const mode = parseInt(btn.dataset.mode, 10);
      setMglruInstant(mode);
    });
  }
});

// Optimistic Switch Status Badge Updates
toggleBypass?.addEventListener("change", (e) => {
  haptic(10);
  if (badgeBypass) {
    badgeBypass.textContent = e.target.checked ? "Active" : "Off";
    badgeBypass.classList.toggle("is-off", !e.target.checked);
  }
});

toggleFastCharge?.addEventListener("change", (e) => {
  haptic(10);
  if (badgeFastCharge) {
    badgeFastCharge.textContent = e.target.checked ? "Active" : "Off";
    badgeFastCharge.classList.toggle("is-off", !e.target.checked);
  }
});

toggleScreenOff?.addEventListener("change", (e) => {
  haptic(10);
  if (badgeScreenOff) {
    badgeScreenOff.textContent = e.target.checked ? "Active" : "Off";
    badgeScreenOff.classList.toggle("is-off", !e.target.checked);
  }
});

toggleWakelock?.addEventListener("change", (e) => {
  haptic(10);
  if (badgeWakelock) {
    badgeWakelock.textContent = e.target.checked ? "Active" : "Off";
    badgeWakelock.classList.toggle("is-off", !e.target.checked);
  }
});

toggleDynFsync?.addEventListener("change", (e) => {
  haptic(10);
  if (badgeDynFsync) {
    badgeDynFsync.textContent = e.target.checked ? "Active" : "Off";
    badgeDynFsync.classList.toggle("is-off", !e.target.checked);
  }
});

toggleThermal?.addEventListener("change", (e) => {
  haptic(10);
  if (badgeThermal) {
    badgeThermal.textContent = e.target.checked ? "Active" : "Bypass";
    badgeThermal.classList.toggle("is-off", !e.target.checked);
  }
});

selectTcp?.addEventListener("change", (e) => {
  haptic(10);
  if (badgeTcp) {
    badgeTcp.textContent = e.target.value;
    badgeTcp.classList.remove("is-off");
  }
});

selectWifiLl?.addEventListener("change", (e) => {
  haptic(10);
  if (badgeWifiLl) {
    const v = e.target.value;
    badgeWifiLl.textContent = v === "1" ? "Always On" : v === "0" ? "Off" : "Auto";
    badgeWifiLl.classList.toggle("is-off", v === "0");
  }
});

btnApply?.addEventListener("click", () => {
  haptic(20);
  applyChanges(false);
});

// Periodic telemetry poll (Non-blocking, paused during touch/gestures)
setInterval(updateTelemetry, 3500);

// Initialize on Load
document.addEventListener("DOMContentLoaded", () => {
  refreshState().then(() => Promise.all([refreshChargeLimit(), refreshCrashlog(), refreshNetlog(), refreshSpoof()]));
});

// Read versions only when About is opened or refreshed.
const aboutPanel = document.getElementById("about-panel");
const aboutRefresh = document.getElementById("btn-about-refresh");
let aboutLoaded = false;
async function refreshAbout() {
  if (aboutRefresh.disabled) return;
  aboutRefresh.disabled = true;
  const fields = ["kernel", "susfs", "nomount", "droidspace"];
  fields.forEach(name => { document.getElementById(`about-${name}`).textContent = "Checking..."; });
  try {
    const { errno, stdout } = await exec(`
      KI_ABOUT_CHECK=1
      printf 'KERNEL=%s\n' "$(uname -r)"
      SUSFS=""
      for tool in /data/adb/ksu/bin/ksu_susfs /data/adb/modules/susfs4ksu/ksu_susfs /data/adb/modules/susfs4ksu/tools/ksu_susfs; do
        [ -x "$tool" ] || continue
        SUSFS=$("$tool" show version 2>/dev/null | head -n 1)
        [ -n "$SUSFS" ] && break
      done
      printf 'SUSFS=%s\n' "$SUSFS"
      printf 'NOMOUNT=%s\n' "$(cat /sys/module/nomount/version 2>/dev/null | head -n 1)"
      PACKAGES=$(pm list packages 2>/dev/null | sed -n '/[Dd][Rr][Oo][Ii][Dd][Ss][Pp][Aa][Cc][Ee]/s/^package://p')
      DROIDSPACE=""
      for pkg in $PACKAGES; do
        VERSION=$(dumpsys package "$pkg" 2>/dev/null | sed -n 's/^[[:space:]]*versionName=//p' | head -n 1)
        [ -n "$DROIDSPACE" ] && DROIDSPACE="$DROIDSPACE; "
        DROIDSPACE="$DROIDSPACE$pkg ($VERSION)"
      done
      printf 'DROIDSPACE=%s\n' "$DROIDSPACE"
    `);
    if (Number(errno) !== 0) throw new Error("Version query failed");
    const versions = {};
    stdout.split("\n").forEach(line => {
      const split = line.indexOf("=");
      if (split > 0) versions[line.slice(0, split).toLowerCase()] = line.slice(split + 1).trim();
    });
    aboutLoaded = true;
    fields.forEach(name => {
      document.getElementById(`about-${name}`).textContent = versions[name] ||
        (name === "droidspace" ? "App not detected" : "Version unavailable");
    });
  } catch (err) {
    fields.forEach(name => { document.getElementById(`about-${name}`).textContent = "Unable to check"; });
    showToast("Unable to read component versions", true);
  } finally {
    aboutRefresh.disabled = false;
  }
}
const settingsPanel = document.getElementById("settings-panel");
const settingsDock = document.getElementById("settings-dock");
const pageTabs = [document.getElementById("tab-settings"), document.getElementById("tab-about")];
let selectedPageTab = 0;
let tabTransitionId = 0;
let tabAnimations = [];
async function selectPageTab(index) {
  if (index === selectedPageTab) return;
  selectedPageTab = index;
  const transitionId = ++tabTransitionId;
  tabAnimations.forEach(animation => animation.cancel());
  tabAnimations = [];
  pageTabs.forEach((tab, i) => {
    tab.setAttribute("aria-selected", String(i === index));
    tab.tabIndex = i === index ? 0 : -1;
  });
  const panels = [settingsPanel, aboutPanel];
  const outgoing = panels.find(panel => !panel.hidden);
  const incoming = panels[index];
  const animate = typeof incoming.animate === "function" &&
    !window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  if (animate && outgoing !== incoming) {
    const fadeOut = outgoing.animate([{ opacity: 1 }, { opacity: 0 }],
      { duration: 80, easing: "ease-out", fill: "forwards" });
    tabAnimations.push(fadeOut);
    await fadeOut.finished.catch(() => {});
    if (transitionId !== tabTransitionId) return;
  }
  panels.forEach((panel, i) => { panel.hidden = i !== index; });
  settingsDock.hidden = index !== 0;
  tabAnimations.forEach(animation => animation.cancel());
  tabAnimations = [];
  if (index === 1 && !aboutLoaded) refreshAbout();
  if (index === 0) refreshChargeLimit();
  if (animate) {
    const fadeIn = incoming.animate(
      [{ opacity: 0, transform: "translateY(4px)" }, { opacity: 1, transform: "translateY(0)" }],
      { duration: 160, easing: "ease-out" });
    tabAnimations.push(fadeIn);
    await fadeIn.finished.catch(() => {});
    if (transitionId !== tabTransitionId) return;
    tabAnimations = [];
  }
}
pageTabs.forEach((tab, index) => {
  tab.addEventListener("click", () => selectPageTab(index));
  tab.addEventListener("keydown", event => {
    let next;
    if (event.key === "ArrowLeft" || event.key === "ArrowRight") next = 1 - index;
    else if (event.key === "Home") next = 0;
    else if (event.key === "End") next = 1;
    else return;
    event.preventDefault();
    selectPageTab(next);
    pageTabs[next].focus();
  });
});
aboutRefresh?.addEventListener("click", refreshAbout);

// The charging limit applies immediately and runs independently of the WebUI.
const chargeLimitToggle = document.getElementById("toggle-charge-limit");
const chargeLimitStatus = document.getElementById("charge-limit-status");
let chargeLimitBusy = false;
let chargeLimitAutoBypass = false;
async function refreshChargeLimit() {
  if (chargeLimitBusy) return;
  try {
    const { errno, stdout } = await exec(`
      KI_CHARGE_CHECK=1
      BIN=/data/adb/modules/ki_optimizer/bin/ki-charge-limit
      if [ -x "$BIN" ] && [ -w /sys/class/power_supply/battery/battery_input_suspend ] &&
         [ -w /sys/class/power_supply/battery/bypass_charging ] && [ -r /sys/class/power_supply/battery/night_charging ]; then
        echo SUPPORTED=1
        "$BIN" status
        printf 'BYPASS=%s\n' "$(cat /sys/class/power_supply/battery/bypass_charging)"
      else
        echo SUPPORTED=0
      fi
    `);
    if (Number(errno) !== 0) throw new Error("Unable to read charging limit");
    const props = Object.fromEntries(stdout.trim().split("\n").map(line => {
      const split = line.indexOf("=");
      return [line.slice(0, split), line.slice(split + 1)];
    }));
    chargeLimitToggle.disabled = !isKiKernelActive || props.SUPPORTED !== "1";
    chargeLimitToggle.checked = props.ENABLED === "1";
    chargeLimitAutoBypass = props.AUTO_BYPASS === "1";
    if (props.SUPPORTED === "1") {
      updateFeatureRow(rowBypass, toggleBypass, badgeBypass, true, props.BYPASS === "1", "Active", "Off");
      toggleBypass.disabled = chargeLimitAutoBypass;
    }
    chargeLimitStatus.textContent = props.SUPPORTED === "1" ? (props.STATUS || "Off") : "Unavailable on this device";
  } catch (_) {
    chargeLimitToggle.disabled = true;
    chargeLimitStatus.textContent = "Unable to check charging limit";
  }
}
chargeLimitToggle?.addEventListener("change", async () => {
  if (chargeLimitBusy || !isKiKernelActive) return;
  chargeLimitBusy = true;
  chargeLimitToggle.disabled = true;
  const enabled = chargeLimitToggle.checked;
  chargeLimitStatus.textContent = enabled ? "Starting..." : "Stopping...";
  try {
    const result = await exec(`/data/adb/modules/ki_optimizer/bin/ki-charge-limit ${enabled ? "on" : "off"}`);
    if (Number(result.errno) !== 0) throw new Error(result.stderr || "Charging limit failed");
    haptic(10);
    showToast(enabled ? "Charging limit enabled" : "Charging limit disabled");
  } catch (error) {
    showToast(error.message, true);
  } finally {
    chargeLimitBusy = false;
    await refreshChargeLimit();
  }
});
document.addEventListener("visibilitychange", () => {
  if (!document.hidden) refreshChargeLimit();
});

// SOD / crash logger: opt-in, applies immediately, resumed on boot by service.sh.
const CRASHLOG_BIN = "/data/adb/modules/ki_optimizer/bin/ki-crashlog";
const crashlogToggle = document.getElementById("toggle-crashlog");
const crashlogStatus = document.getElementById("crashlog-status");
const crashlogExport = document.getElementById("btn-crashlog-export");
let crashlogBusy = false;
async function refreshCrashlog() {
  if (crashlogBusy || !crashlogToggle) return;
  try {
    const { errno, stdout } = await exec(`[ -x ${CRASHLOG_BIN} ] && ${CRASHLOG_BIN} status`);
    if (Number(errno) !== 0) throw new Error("Unable to read crash logger");
    const props = Object.fromEntries(stdout.trim().split("\n").map(line => {
      const split = line.indexOf("=");
      return [line.slice(0, split), line.slice(split + 1)];
    }));
    const saved = parseInt(props.SAVED || "0", 10) || 0;
    crashlogToggle.disabled = !isKiKernelActive;
    crashlogToggle.checked = props.ENABLED === "1";
    crashlogExport.disabled = !isKiKernelActive || (props.ENABLED !== "1" && saved === 0);
    let text = props.ENABLED !== "1" ? "Off" :
      props.RUNNING === "1" ? "Logging to /data/adb/ki_crashlog" : "Enabled, not running";
    if (saved > 0) text += ` · ${saved} previous boot${saved > 1 ? "s" : ""} saved (last ${props.LAST})`;
    crashlogStatus.textContent = text;
  } catch (_) {
    crashlogToggle.disabled = true;
    crashlogExport.disabled = true;
    crashlogStatus.textContent = "Unable to check crash logger";
  }
}
crashlogToggle?.addEventListener("change", async () => {
  if (crashlogBusy || !isKiKernelActive) return;
  crashlogBusy = true;
  crashlogToggle.disabled = true;
  const enabled = crashlogToggle.checked;
  crashlogStatus.textContent = enabled ? "Starting..." : "Stopping...";
  try {
    const result = await exec(`${CRASHLOG_BIN} ${enabled ? "on" : "off"}`);
    if (Number(result.errno) !== 0) throw new Error(result.stderr || "Crash logger failed");
    haptic(10);
    showToast(enabled ? "Crash logger enabled" : "Crash logger disabled");
  } catch (error) {
    showToast(error.message, true);
  } finally {
    crashlogBusy = false;
    await refreshCrashlog();
  }
});
crashlogExport?.addEventListener("click", async () => {
  if (crashlogBusy || !isKiKernelActive) return;
  crashlogBusy = true;
  crashlogExport.disabled = true;
  try {
    const result = await exec(`${CRASHLOG_BIN} export`);
    if (Number(result.errno) !== 0) throw new Error(result.stderr || "Export failed");
    haptic(10);
    showToast(`Saved ${result.stdout.trim().replace("/sdcard/", "")}`);
  } catch (error) {
    showToast(error.message, true);
  } finally {
    crashlogBusy = false;
    await refreshCrashlog();
  }
});
document.addEventListener("visibilitychange", () => {
  if (!document.hidden) refreshCrashlog();
});

// Game network logger: opt-in, applies immediately, resumed on boot by service.sh.
const NETLOG_BIN = "/data/adb/modules/ki_optimizer/bin/ki-netlog";
const netlogToggle = document.getElementById("toggle-netlog");
const netlogStatus = document.getElementById("netlog-status");
const netlogSessions = document.getElementById("netlog-sessions");
const GAME_NAMES = {
  "com.mobile.legends": "Mobile Legends",
  "com.dts.freefireth": "Free Fire",
  "com.tencent.ig": "PUBG Mobile",
  "com.pubg.imobile": "BGMI",
  "com.garena.game.codm": "Call of Duty Mobile",
  "com.activision.callofduty.shooter": "Call of Duty Mobile",
  "com.riotgames.league.wildrift": "Wild Rift",
  "com.garena.game.kgid": "Arena of Valor",
  "com.miHoYo.GenshinImpact": "Genshin Impact",
  "com.HoYoverse.hkrpgoversea": "Honkai: Star Rail",
  "com.HoYoverse.nap": "Zenless Zone Zero",
  "com.epicgames.fortnite": "Fortnite"
};
let netlogBusy = false;

function netlogGameName(pkg) {
  return GAME_NAMES[pkg] || pkg || "Unknown game";
}

function parseNetlogSession(line) {
  const s = {};
  line.trim().split(/\s+/).forEach(kv => {
    const i = kv.indexOf("=");
    if (i > 0) s[kv.slice(0, i)] = kv.slice(i + 1);
  });
  return s;
}

function renderNetlogSession(s) {
  const item = document.createElement("div");
  item.className = "netlog-session";
  const line = (cls, ...parts) => {
    const p = document.createElement("p");
    if (cls) p.className = cls;
    p.append(...parts);
    item.append(p);
  };
  const strong = text => {
    const b = document.createElement("strong");
    b.textContent = text;
    return b;
  };

  const end = /^(\d{4})(\d{2})(\d{2})_(\d{2})(\d{2})$/.exec(s.END || "");
  const when = end ? `${end[3]}/${end[2]} ${end[4]}:${end[5]}` : (s.END || "");
  const mins = Math.max(1, Math.round((Number(s.DUR) || 0) / 60));
  const dur = mins >= 60 ? `${Math.floor(mins / 60)} h ${mins % 60} min` : `${mins} min`;
  const net = s.NET === "wifi" ? "Wi-Fi" : s.NET === "cell" ? "Mobile data" : (s.NET || "Unknown network");
  line("", strong(netlogGameName(s.GAME)), ` · ${when} · ${dur} · ${net}`);

  // Spikes are counted on the game server when it answers ping, else on the internet.
  const useSrv = s.SRV_AVG !== undefined;
  const k = useSrv ? "SRV" : "NET";
  if (s[`${k}_AVG`] !== undefined) {
    line("", `Ping ${s[`${k}_AVG`]} ms ${useSrv ? "to the game server" : "to the internet"} · jitter ${s[`${k}_JIT`]} ms · loss ${s[`${k}_LOSS`]}% · max ${s[`${k}_MAX`]} ms`);
  } else {
    line("netlog-warn", `No ping replies (loss ${s[`${k}_LOSS`] || "100"}%)`);
  }
  const extra = [];
  if (useSrv && s.NET_AVG !== undefined) extra.push(`internet ${s.NET_AVG} ms`);
  if (s.GW_AVG !== undefined) extra.push(`router ${s.GW_AVG} ms (max ${s.GW_MAX} ms)`);
  if (extra.length) line("netlog-meta", extra.join(" · "));
  if (s.SRV_NOPING) line("netlog-meta", "The game server does not answer ping, so internet ping is shown.");

  const spikes = Number(s.SPIKES) || 0;
  if (spikes) {
    const local = Number(s.SPK_LOCAL) || 0;
    const weak = Number(s.SPK_WEAK) || 0;
    const other = spikes - local - weak;
    const causes = [];
    if (local) causes.push(`${local} Wi-Fi/router`);
    if (weak) causes.push(`${weak} weak signal`);
    if (other) causes.push(`${other} ${useSrv ? "server/internet" : "internet"}`);
    const worst = s.WORST ? ` · worst ${s.WORST.replace("@", " ms at ")}` : "";
    line("netlog-warn", `${spikes} lag spike${spikes > 1 ? "s" : ""} over 150 ms: ${causes.join(", ")}${worst}`);
  } else {
    line("", "No lag spikes over 150 ms");
  }
  if (s.SIG_AVG !== undefined) line("netlog-meta", `Signal average ${s.SIG_AVG} dBm, weakest ${s.SIG_MIN} dBm`);
  if (s.FILE) line("netlog-meta", `Download/Ki-NetLog/${s.FILE}`);
  return item;
}

async function refreshNetlog() {
  if (netlogBusy || !netlogToggle) return;
  try {
    const { errno, stdout } = await exec(`[ -x ${NETLOG_BIN} ] && ${NETLOG_BIN} status`);
    if (Number(errno) !== 0) throw new Error("Unable to read network logger");
    const props = {};
    const sessions = [];
    stdout.trim().split("\n").forEach(line => {
      if (line.startsWith("S=")) {
        sessions.push(parseNetlogSession(line.slice(2)));
        return;
      }
      const split = line.indexOf("=");
      if (split > 0) props[line.slice(0, split)] = line.slice(split + 1);
    });
    netlogToggle.disabled = !isKiKernelActive;
    netlogToggle.checked = props.ENABLED === "1";
    netlogStatus.textContent = props.ENABLED !== "1" ? "Off" :
      props.RUNNING !== "1" ? "Enabled, not running" :
      props.ACTIVE ? `Logging ${netlogGameName(props.ACTIVE)}` :
      "Waiting for a game from the Ki-Daemon game list";
    netlogSessions.replaceChildren(...sessions.reverse().map(renderNetlogSession));
    netlogSessions.hidden = sessions.length === 0;
  } catch (_) {
    netlogToggle.disabled = true;
    netlogStatus.textContent = "Unable to check network logger";
  }
}
netlogToggle?.addEventListener("change", async () => {
  if (netlogBusy || !isKiKernelActive) return;
  netlogBusy = true;
  netlogToggle.disabled = true;
  const enabled = netlogToggle.checked;
  netlogStatus.textContent = enabled ? "Starting..." : "Stopping...";
  try {
    const result = await exec(`${NETLOG_BIN} ${enabled ? "on" : "off"}`);
    if (Number(result.errno) !== 0) throw new Error(result.stderr || "Network logger failed");
    haptic(10);
    showToast(enabled ? "Game network logger enabled" : "Game network logger disabled");
  } catch (error) {
    showToast(error.message, true);
  } finally {
    netlogBusy = false;
    await refreshNetlog();
  }
});
document.addEventListener("visibilitychange", () => {
  if (!document.hidden) refreshNetlog();
});

// Device model spoof: saved here, applied by post-fs-data.sh on the next boot.
const SPOOF_BIN = "/data/adb/modules/ki_optimizer/bin/ki-spoof";
// Global model numbers from github.com/KHwang9883/MobileModels (brands/xiaomi_en.md).
// Xiaomi/POCO presets keep the real brand and manufacturer, so Xiaomi-only features stay.
const SPOOF_PRESETS = [
  { group: "Xiaomi", name: "Xiaomi 17 Ultra", brand: "", manufacturer: "", model: "2512BPNDAG", marketname: "Xiaomi 17 Ultra" },
  { group: "Xiaomi", name: "Leica Leitzphone powered by Xiaomi", brand: "", manufacturer: "", model: "25128PNA1G", marketname: "Leica Leitzphone powered by Xiaomi" },
  { group: "Xiaomi", name: "Xiaomi 17", brand: "", manufacturer: "", model: "25113PN0EG", marketname: "Xiaomi 17" },
  { group: "Xiaomi", name: "Xiaomi 17T Pro", brand: "", manufacturer: "", model: "2602EPTC0G", marketname: "Xiaomi 17T Pro" },
  { group: "Xiaomi", name: "Xiaomi 17T", brand: "", manufacturer: "", model: "2602DPT53G", marketname: "Xiaomi 17T" },
  { group: "Xiaomi", name: "Xiaomi 15 Ultra", brand: "", manufacturer: "", model: "25010PN30G", marketname: "Xiaomi 15 Ultra" },
  { group: "Xiaomi", name: "Xiaomi 15", brand: "", manufacturer: "", model: "24129PN74G", marketname: "Xiaomi 15" },
  { group: "Xiaomi", name: "Xiaomi 15T Pro", brand: "", manufacturer: "", model: "2506BPN68G", marketname: "Xiaomi 15T Pro" },
  { group: "Xiaomi", name: "Xiaomi 15T", brand: "", manufacturer: "", model: "25069PTEBG", marketname: "Xiaomi 15T" },
  { group: "Xiaomi", name: "Xiaomi 14 Ultra", brand: "", manufacturer: "", model: "24030PN60G", marketname: "Xiaomi 14 Ultra" },
  { group: "Xiaomi", name: "Xiaomi 14", brand: "", manufacturer: "", model: "23127PN0CG", marketname: "Xiaomi 14" },
  { group: "Xiaomi", name: "Xiaomi 14T Pro", brand: "", manufacturer: "", model: "2407FPN8EG", marketname: "Xiaomi 14T Pro" },
  { group: "Xiaomi", name: "Xiaomi 14T", brand: "", manufacturer: "", model: "2406APNFAG", marketname: "Xiaomi 14T" },
  { group: "Xiaomi", name: "Xiaomi MIX Flip", brand: "", manufacturer: "", model: "2405CPX3DG", marketname: "Xiaomi MIX Flip" },
  { group: "POCO", name: "POCO F8 Ultra", brand: "", manufacturer: "", model: "25102PCBEG", marketname: "POCO F8 Ultra" },
  { group: "POCO", name: "POCO F8 Pro", brand: "", manufacturer: "", model: "2510DPC44G", marketname: "POCO F8 Pro" },
  { group: "POCO", name: "POCO F7 Ultra", brand: "", manufacturer: "", model: "24122RKC7G", marketname: "POCO F7 Ultra" },
  { group: "POCO", name: "POCO F6 Pro", brand: "", manufacturer: "", model: "23113RKC6G", marketname: "POCO F6 Pro" },
  { group: "Xiaomi Pad", name: "Xiaomi Pad 8 Pro", brand: "", manufacturer: "", model: "25091RP04G", marketname: "Xiaomi Pad 8 Pro" },
  { group: "Xiaomi Pad", name: "Xiaomi Pad 8", brand: "", manufacturer: "", model: "25097RP43G", marketname: "Xiaomi Pad 8" },
  { group: "Xiaomi Pad", name: "Xiaomi Pad 7 Pro", brand: "", manufacturer: "", model: "24091RPADG", marketname: "Xiaomi Pad 7 Pro" },
  { group: "Xiaomi Pad", name: "Xiaomi Pad 7", brand: "", manufacturer: "", model: "2410CRP4CG", marketname: "Xiaomi Pad 7" },
  { group: "Xiaomi Pad", name: "Xiaomi Pad 6S Pro 12.4", brand: "", manufacturer: "", model: "24018RPACG", marketname: "Xiaomi Pad 6S Pro 12.4" },
  { group: "Xiaomi Pad", name: "Xiaomi Pad mini", brand: "", manufacturer: "", model: "25079RPDCG", marketname: "Xiaomi Pad mini" },
  { group: "Other brands", name: "Samsung Galaxy S24 Ultra", brand: "samsung", manufacturer: "samsung", model: "SM-S928B", marketname: "Galaxy S24 Ultra" },
  { group: "Other brands", name: "Samsung Galaxy S23 Ultra", brand: "samsung", manufacturer: "samsung", model: "SM-S918B", marketname: "Galaxy S23 Ultra" },
  { group: "Other brands", name: "ASUS ROG Phone 5", brand: "asus", manufacturer: "asus", model: "ASUS_I005D", marketname: "ROG Phone 5" },
  { group: "Other brands", name: "OnePlus 12", brand: "OnePlus", manufacturer: "OnePlus", model: "CPH2581", marketname: "OnePlus 12" },
  { group: "Other brands", name: "Google Pixel 8 Pro", brand: "google", manufacturer: "Google", model: "Pixel 8 Pro", marketname: "Pixel 8 Pro" }
];
const SPOOF_KEYS = ["model", "marketname", "brand", "manufacturer"];
// Same rule as ki-spoof: no quotes or shell characters reach the command line.
const SPOOF_VALID = /^[A-Za-z0-9 ._+()-]{0,64}$/;
const spoofSelect = document.getElementById("select-spoof");
const spoofStatus = document.getElementById("spoof-status");
const spoofSave = document.getElementById("btn-spoof-save");
const spoofOff = document.getElementById("btn-spoof-off");
const spoofInputs = Object.fromEntries(SPOOF_KEYS.map(k => [k, document.getElementById(`spoof-${k}`)]));
let spoofBusy = false;

const spoofGroups = {};
SPOOF_PRESETS.forEach((preset, i) => {
  if (!spoofGroups[preset.group]) {
    spoofGroups[preset.group] = document.createElement("optgroup");
    spoofGroups[preset.group].label = preset.group;
    spoofSelect?.append(spoofGroups[preset.group]);
  }
  const opt = document.createElement("option");
  opt.value = String(i);
  opt.textContent = preset.name;
  spoofGroups[preset.group].append(opt);
});

function spoofValues() {
  return Object.fromEntries(SPOOF_KEYS.map(k => [k, spoofInputs[k].value.trim()]));
}

function syncSpoofPreset() {
  const v = spoofValues();
  const i = SPOOF_PRESETS.findIndex(p => SPOOF_KEYS.every(k => p[k] === v[k]));
  spoofSelect.value = i >= 0 ? String(i) : "";
}

spoofSelect?.addEventListener("change", () => {
  const preset = SPOOF_PRESETS[Number(spoofSelect.value)];
  if (!preset || spoofSelect.value === "") return;
  SPOOF_KEYS.forEach(k => {
    spoofInputs[k].value = preset[k];
    spoofInputs[k].classList.remove("is-invalid");
  });
  haptic(10);
});
SPOOF_KEYS.forEach(k => spoofInputs[k]?.addEventListener("input", () => {
  spoofInputs[k].classList.toggle("is-invalid", !SPOOF_VALID.test(spoofInputs[k].value.trim()));
  syncSpoofPreset();
}));

function spoofLabel(name, model) {
  return !name || name === model ? model : `${name} (${model})`;
}

// fill=false keeps unsaved edits (used when the WebUI comes back to the front).
async function refreshSpoof(fill = true) {
  if (spoofBusy || !spoofSelect) return;
  try {
    const { errno, stdout } = await exec(`[ -x ${SPOOF_BIN} ] && ${SPOOF_BIN} status`);
    if (Number(errno) !== 0) throw new Error("Unable to read device spoof");
    const props = {};
    stdout.trim().split("\n").forEach(line => {
      const split = line.indexOf("=");
      if (split > 0) props[line.slice(0, split)] = line.slice(split + 1);
    });
    const enabled = props.ENABLED === "1";
    const realName = props.REAL_MARKETNAME || props.REAL_MODEL || props.LIVE_MODEL || "this phone";
    const liveSpoofed = props.REAL_MODEL && props.LIVE_MODEL !== props.REAL_MODEL;
    const target = spoofLabel(props.MARKETNAME, props.MODEL);
    spoofStatus.classList.toggle("is-warning", props.GUARD === "1");
    if (props.GUARD === "1") {
      spoofStatus.textContent = "Turned off automatically: the phone did not finish booting twice with the spoof.";
    } else if (enabled) {
      spoofStatus.textContent = props.LIVE_MODEL === props.MODEL ?
        `Active · apps see ${target}` : `Saved · reboot to show as ${target}`;
    } else {
      spoofStatus.textContent = liveSpoofed ?
        `Off · reboot to restore ${realName}` : `Off · apps see ${spoofLabel(realName, props.LIVE_MODEL || "?")}`;
    }
    SPOOF_KEYS.forEach(k => {
      if (!fill) return;
      spoofInputs[k].value = props[k.toUpperCase()] || "";
      spoofInputs[k].placeholder = k === "model" ? (props.REAL_MODEL || "") :
        k === "marketname" ? (props.REAL_MARKETNAME || "") : "Keep original";
      spoofInputs[k].classList.remove("is-invalid");
    });
    if (fill) syncSpoofPreset();
    spoofSave.disabled = !isKiKernelActive;
    spoofOff.disabled = !isKiKernelActive || (!enabled && !liveSpoofed);
  } catch (_) {
    spoofSave.disabled = true;
    spoofOff.disabled = true;
    spoofStatus.textContent = "Unable to check device spoof";
  }
}

async function runSpoof(args, okMessage) {
  if (spoofBusy || !isKiKernelActive) return;
  spoofBusy = true;
  spoofSave.disabled = true;
  spoofOff.disabled = true;
  try {
    const result = await exec(`${SPOOF_BIN} ${args}`);
    if (Number(result.errno) !== 0) throw new Error(result.stderr || "Device spoof failed");
    haptic(10);
    showToast(okMessage);
  } catch (error) {
    showToast(error.message, true);
  } finally {
    spoofBusy = false;
    await refreshSpoof();
  }
}

spoofSave?.addEventListener("click", () => {
  const v = spoofValues();
  const bad = SPOOF_KEYS.filter(k => !SPOOF_VALID.test(v[k]));
  bad.forEach(k => spoofInputs[k].classList.add("is-invalid"));
  if (bad.length) {
    showToast("Use letters, digits, space and . _ + ( ) - only", true);
    return;
  }
  if (!v.model) {
    spoofInputs.model.classList.add("is-invalid");
    showToast("Model is required", true);
    return;
  }
  runSpoof(`set '${v.brand}' '${v.manufacturer}' '${v.model}' '${v.marketname}'`, "Saved. Reboot to apply");
});
spoofOff?.addEventListener("click", () => runSpoof("off", "Spoof off. Reboot to restore the real model"));
document.addEventListener("visibilitychange", () => {
  if (!document.hidden) refreshSpoof(false);
});
