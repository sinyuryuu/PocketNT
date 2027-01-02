package com.pocketnt.app;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.content.res.Resources;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.TransportInfo;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;
import android.nfc.NfcAdapter;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.provider.Settings;
import android.telephony.SignalStrength;
import android.telephony.SubscriptionManager;
import android.telephony.TelephonyManager;
import android.view.WindowManager;

/**
 * What the taskbar and its Quick Settings show of the phone: the network, Bluetooth, NFC, the battery saver, another screen, the virtual
 * mouse and the brightness. All of it is what Android tells every app, so nothing is asked of the user: the name of the Wi-Fi network,
 * for one, would need the permission for the location.
 *
 * <p>Nothing here looks again and again. Android tells of another network and of the battery saver; the rest is only seen in Quick
 * Settings, which ask for it when they open.
 */
final class PhoneStatus {
    // The same as in driver/common/status.hpp.
    private static final int VALID = 1, BT_PRESENT = 1 << 1, BT_ON = 1 << 2, BT_CONNECTED = 1 << 3, NFC_PRESENT = 1 << 4, NFC_ON = 1 << 5,
            BATTERY_SAVER = 1 << 6, EXTERNAL_CONNECTED = 1 << 7, EXTERNAL_ACTIVE = 1 << 8, MOUSE_MODE = 1 << 9, AWAKE = 1 << 10, VPN = 1 << 11,
            OWN_BRIGHTNESS = 1 << 12;
    private static final int NET_OFFLINE = 0, NET_WIFI = 1, NET_CELLULAR = 2, NET_ETHERNET = 3, NET_VPN_ONLY = 4;

    private static final int SOON_MS = 500;  // the signal changes often, and several things change together

    // The curve between what the eye sees, which Android's own slider shows, and the light of the screen.
    private static final double R = 0.5, A = 0.17883277, B = 0.28466892, C = 0.55991073;

    private final Context app;
    private final Session session;
    private final Handler main = new Handler(Looper.getMainLooper());
    private boolean monitoring;
    private int ownBrightness;  // 1 to 100, chosen in Quick Settings for our windows; 0: as Android has it
    private String lastSent = "";

    private final Runnable push = () -> push(false);

    private final BroadcastReceiver saver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            session.tellBattery();
            push(false);
        }
    };

    private final ConnectivityManager.NetworkCallback network = new ConnectivityManager.NetworkCallback() {
        @Override
        public void onCapabilitiesChanged(Network n, NetworkCapabilities caps) {
            pushSoon();
        }

        @Override
        public void onLost(Network n) {
            pushSoon();
        }
    };

    PhoneStatus(Context app, Session session) {
        this.app = app;
        this.session = session;
    }

    void startMonitoring() {
        if (!monitoring) {
            monitoring = true;
            IntentFilter f = new IntentFilter(PowerManager.ACTION_POWER_SAVE_MODE_CHANGED);
            f.addAction(WifiManager.RSSI_CHANGED_ACTION);
            app.registerReceiver(saver, f);
            try {
                app.getSystemService(ConnectivityManager.class).registerDefaultNetworkCallback(network, main);
            } catch (RuntimeException ignored) {  // Android allows an app only so many of them
            }
        }
        push(true);
    }

    void stopMonitoring() {
        ownBrightness = 0;
        if (!monitoring) return;
        monitoring = false;
        main.removeCallbacks(push);
        app.unregisterReceiver(saver);
        try {
            app.getSystemService(ConnectivityManager.class).unregisterNetworkCallback(network);
        } catch (RuntimeException ignored) {  // it was not registered
        }
    }

    void pushSoon() {
        if (!monitoring || main.hasCallbacks(push)) return;
        main.postDelayed(push, SOON_MS);
    }

    // ---- The brightness ----

    /** For our windows only, and while they are in front: Android's own setting would need a permission that few apps should have. */
    void setBrightness(int percent) {
        ownBrightness = Math.max(0, Math.min(100, percent));
        push(false);
    }

    /** What a window of ours asks for. */
    float windowBrightness() {
        if (ownBrightness == 0) return WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE;
        double g = ownBrightness / 100.0;
        double v = g <= R ? (g / R) * (g / R) : Math.exp((g - C) / A) + B;
        return (float) Math.max(0.004, Math.min(1.0, v / 12.0));
    }

    private int brightness() {
        if (ownBrightness > 0) return ownBrightness;
        int raw = Settings.System.getInt(app.getContentResolver(), Settings.System.SCREEN_BRIGHTNESS, 128), most = 255;
        // Some phones count further. Others say so, but tell apps 1 to 255 as all did before: full was 40 percent there. So their
        // number counts from when it was seen above 255 once.
        android.content.SharedPreferences kept = app.getSharedPreferences("app", Context.MODE_PRIVATE);
        if (raw > 255 && !kept.getBoolean("fine brightness", false)) kept.edit().putBoolean("fine brightness", true).apply();
        if (raw > 255 || kept.getBoolean("fine brightness", false)) {
            try {
                int id = Resources.getSystem().getIdentifier("config_screenBrightnessSettingMaximum", "integer", "android");
                if (id != 0) most = Math.max(most, Resources.getSystem().getInteger(id));
            } catch (Resources.NotFoundException ignored) {
            }
        }
        double v = Math.max(0.0, Math.min(1.0, raw / (double) Math.max(most, raw))) * 12.0;
        double g = v <= 1.0 ? R * Math.sqrt(v) : A * Math.log(v - B) + C;
        return Math.max(1, Math.min(100, (int) Math.round(g * 100.0)));
    }

    // ---- What is told ----

    boolean isBatterySaver() {
        PowerManager power = app.getSystemService(PowerManager.class);
        return power != null && power.isPowerSaveMode();
    }

    void push(boolean force) {
        main.removeCallbacks(push);
        Link link = session.link();
        if (link == null) return;

        int flags = VALID;
        if (isBatterySaver()) flags |= BATTERY_SAVER;
        if (ExternalOutput.externalDisplays(app).length > 0) flags |= EXTERNAL_CONNECTED;
        if (session.external().isActive()) flags |= EXTERNAL_ACTIVE;
        if (app.getSharedPreferences("app", Context.MODE_PRIVATE).getBoolean("mouse mode", false)) flags |= MOUSE_MODE;
        if (session.awake()) flags |= AWAKE;
        if (ownBrightness > 0) flags |= OWN_BRIGHTNESS;

        NfcAdapter nfc = NfcAdapter.getDefaultAdapter(app);
        if (nfc != null) flags |= NFC_PRESENT | (nfc.isEnabled() ? NFC_ON : 0);

        String bluetooth = "";
        if (app.getPackageManager().hasSystemFeature(PackageManager.FEATURE_BLUETOOTH)) {
            flags |= BT_PRESENT;
            // The adapter itself wants a permission before Android 12, the setting does not.
            if (Settings.Global.getInt(app.getContentResolver(), Settings.Global.BLUETOOTH_ON, 0) != 0) {
                flags |= BT_ON;
                AudioDeviceInfo at = bluetoothSound();
                if (at != null) {
                    flags |= BT_CONNECTED;
                    String name = String.valueOf(at.getProductName());
                    if (!name.equalsIgnoreCase(Build.MODEL)) bluetooth = name;  // Android says its own name where it does not want to tell
                }
            }
        }

        int type = NET_OFFLINE, bars = 0;
        String name = "";
        ConnectivityManager networks = app.getSystemService(ConnectivityManager.class);
        NetworkCapabilities caps = networks == null ? null : networks.getNetworkCapabilities(networks.getActiveNetwork());
        if (caps != null) {
            boolean vpn = caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN);  // with the network under it, where Android knows that
            if (vpn) flags |= VPN;
            if (caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) {
                type = NET_ETHERNET;
            } else if (caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) {
                type = NET_WIFI;
                WifiInfo wi = wifiInfo(caps);
                int rssi = caps.getSignalStrength();
                if ((rssi == NetworkCapabilities.SIGNAL_STRENGTH_UNSPECIFIED || rssi >= 0) && wi != null)
                    rssi = wi.getRssi();
                bars = wifiBars(rssi);
                if (wi != null) {
                    String ssid = wi.getSSID();
                    if (ssid != null && !ssid.isEmpty() && !ssid.equals("<unknown ssid>") && !ssid.equals("0x")) {
                        if (ssid.length() >= 2 && ssid.startsWith("\"") && ssid.endsWith("\""))
                            ssid = ssid.substring(1, ssid.length() - 1);
                        name = ssid;
                    }
                }
            } else if (caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) {
                type = NET_CELLULAR;
                TelephonyManager phone = activeDataPhone();
                SignalStrength signal = phone == null ? null : phone.getSignalStrength();
                if (signal != null) {
                    bars = Math.max(0, Math.min(4, signal.getLevel()));
                } else {
                    bars = cellBars(caps.getSignalStrength());
                }
                if (phone != null) {
                    name = phone.getNetworkOperatorName();
                    String gen = cellularGen(phone);
                    if (!gen.isEmpty()) name = name.isEmpty() ? gen : (name + " " + gen);
                }
            } else if (vpn) {
                type = NET_VPN_ONLY;
            }
        }

        String line = flags + " " + type + " " + bars + " " + brightness() + "\t" + oneLine(name) + "\t" + oneLine(bluetooth);
        if (!force && line.equals(lastSent)) return;
        lastSent = line;
        link.phoneStatus(line);
    }

    /** Returns the TelephonyManager bound to the active 4G/5G mobile-data SIM on dual-SIM phones. */
    private TelephonyManager activeDataPhone() {
        TelephonyManager phone = app.getSystemService(TelephonyManager.class);
        if (phone == null) return null;
        try {
            int subId = SubscriptionManager.getDefaultDataSubscriptionId();
            if (subId != SubscriptionManager.INVALID_SUBSCRIPTION_ID) {
                TelephonyManager dataPhone = phone.createForSubscriptionId(subId);
                if (dataPhone != null) return dataPhone;
            }
        } catch (RuntimeException ignored) {
        }
        return phone;
    }

    @SuppressWarnings("deprecation")
    private WifiInfo wifiInfo(NetworkCapabilities caps) {
        try {
            TransportInfo ti = caps.getTransportInfo();
            if (ti instanceof WifiInfo) return (WifiInfo) ti;
        } catch (RuntimeException ignored) {
        }
        try {
            WifiManager wm = app.getSystemService(WifiManager.class);
            if (wm != null) return wm.getConnectionInfo();
        } catch (RuntimeException ignored) {
        }
        return null;
    }

    private static int wifiBars(int dbm) {
        if (dbm == NetworkCapabilities.SIGNAL_STRENGTH_UNSPECIFIED || dbm <= -127 || dbm >= 0) return 4;
        if (dbm >= -55) return 4;
        if (dbm >= -67) return 3;
        if (dbm >= -78) return 2;
        return 1;
    }

    private static int cellBars(int dbm) {
        if (dbm == NetworkCapabilities.SIGNAL_STRENGTH_UNSPECIFIED || dbm >= 0) return 4;
        if (dbm >= -85) return 4;
        if (dbm >= -95) return 3;
        if (dbm >= -105) return 2;
        if (dbm >= -115) return 1;
        return 0;
    }

    private static String cellularGen(TelephonyManager phone) {
        try {
            int nt = phone.getDataNetworkType();
            if (nt == 20) return "5G";  // TelephonyManager.NETWORK_TYPE_NR
            if (nt == TelephonyManager.NETWORK_TYPE_LTE || nt == 19) return "4G";
            if (nt == TelephonyManager.NETWORK_TYPE_UMTS || nt == TelephonyManager.NETWORK_TYPE_HSDPA
                    || nt == TelephonyManager.NETWORK_TYPE_HSUPA || nt == TelephonyManager.NETWORK_TYPE_HSPA
                    || nt == TelephonyManager.NETWORK_TYPE_HSPAP || nt == TelephonyManager.NETWORK_TYPE_EVDO_0
                    || nt == TelephonyManager.NETWORK_TYPE_EVDO_A || nt == TelephonyManager.NETWORK_TYPE_EVDO_B)
                return "3G";
            if (nt == TelephonyManager.NETWORK_TYPE_EDGE || nt == TelephonyManager.NETWORK_TYPE_GPRS) return "2G";
        } catch (RuntimeException ignored) {
        }
        return "";
    }

    private AudioDeviceInfo bluetoothSound() {
        for (AudioDeviceInfo d : app.getSystemService(AudioManager.class).getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
            int type = d.getType();
            if (type == AudioDeviceInfo.TYPE_BLUETOOTH_A2DP || type == AudioDeviceInfo.TYPE_BLUETOOTH_SCO
                    || type == 26 || type == 27) return d;  // TYPE_BLE_HEADSET and TYPE_BLE_SPEAKER, from Android 12 on
        }
        return null;
    }

    private static String oneLine(String s) {
        if (s == null) return "";
        s = s.replaceAll("\\s+", " ").trim();
        return s.length() > 60 ? s.substring(0, 60) : s;
    }
}
