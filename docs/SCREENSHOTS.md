# Deltagram Screenshots

All screenshots below are generated reproducibly with real Chatmail profiles (on `nine.testrun.org`) using [`scripts/screenshots/generate_screenshots.py`](../scripts/screenshots/generate_screenshots.py), showcasing multi-profile support with the left vertical profile rail, all 4 built-in themes (Classic, Day, Tinted, Night), groups, broadcast channels, media, voice messages, reactions, replies, global search, encrypted calls, live WebXDC mini-apps, pop-out chat windows, and responsive window sizes.

---

## Messaging, Groups, Channels & Media

### Group Chat & WebXDC Card (Classic Theme + Left Profile Rail)
![Gryffindor Common Room group chat with Hogwarts House Cup WebXDC card](screenshots/02_classic_group_webxdc.png)

### 1:1 Direct Message (Photo, Quoted Reply, Reactions & Voice Waveform)
![Hermione Granger direct message with Great Hall image, reply, reactions, and voice message](screenshots/03_classic_hermione_media.png)

### Broadcast Channel
![The Daily Prophet broadcast channel](screenshots/04_classic_daily_prophet.png)

### Contact Chat & Profile Card
![Albus Dumbledore 1:1 chat and profile modal](screenshots/05_dumbledore_profile.png)

---

## Search, WebXDC, Calls & Pop-out Windows

### Global Search Across Chats & Messages
![Global search for Gryffindor showing matching chats and message snippets](screenshots/15_search_results.png)

### Live WebXDC Mini-App (Hogwarts House Cup)
![Live Hogwarts House Cup WebXDC mini-app running alongside Deltagram](screenshots/14_webxdc_running_tinted.png)

### Encrypted Call Screen
![Outgoing encrypted call to Hermione Granger](screenshots/16_call_screen_hermione.png)

### Pop-out Chat Window
![Gryffindor Common Room popped out as a separate chat window alongside Deltagram](screenshots/17_popout_chat_window.png)

---

## Multi-Profile, Settings, Themes & QR Invite

### Navigation Drawer (Multiple Profiles & Unread Badges)
![Navigation drawer showing 3 profiles: Harry Potter, Half-Blood Prince, and Prongs](screenshots/06_drawer_multi_profiles.png)

### Settings & Profile Overview
![Settings view with Harry Potter profile](screenshots/07_settings_profile.png)

### Chat Settings, Per-Profile Themes & Left Profile Sidebar
![Chat Settings showing Classic, Day, Tinted, Night themes, accent colors, and Show profiles in sidebar](screenshots/08_chat_settings_themes.png)

### QR Invite Code Dialog
![QR Invite Code dialog in Tinted dark theme](screenshots/13_qr_invite_tinted.png)

---

## Built-in Themes (Per-Profile)

### Day Blue Theme — Prongs Profile (Broadcast Channel)
![Day Blue theme on Prongs profile showing Weasleys' Wizard Wheezes channel](screenshots/09_day_theme_prongs_wheezes.png)

### Day Blue Theme — Prongs Profile (Direct Chat)
![Day Blue theme on Prongs profile chatting with Sirius Black](screenshots/10_day_theme_prongs_sirius.png)

### Emerald Night Theme — Half-Blood Prince Profile (Secret Group)
![Emerald Night theme on Half-Blood Prince profile in Dumbledore's Army group](screenshots/11_night_emerald_half_blood_prince.png)

### Tinted Dark Blue Theme — Harry Potter Profile
![Tinted dark-blue theme on Harry Potter profile in Gryffindor Common Room](screenshots/12_tinted_theme_harry_group.png)

---

## Responsive Window Sizes & Onboarding

### Compact Single-Column Window (`440×760`)
<img alt="Compact 440x760 single-column window with left profile rail" src="screenshots/18_compact_small_window.png" width="440" />

### Medium 2-Column Window (`980×740`) with Auto-Update Banner
![Medium 980x740 2-column window showing the auto-update banner](screenshots/19_medium_window_update_banner.png)

### Welcome / Onboarding Screen
![Welcome to Deltagram onboarding screen](screenshots/01_welcome.png)

---

## Reproducing These Screenshots

```bash
# Full fresh run (creates new Chatmail accounts & exchanges all messages):
python3 scripts/screenshots/generate_screenshots.py

# Fast re-capture reusing the seeded accounts in data/screenshot-workspace-multi:
python3 scripts/screenshots/generate_screenshots.py --reuse-state
```
