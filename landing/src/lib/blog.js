import { marked } from 'marked';

export const posts = [
	{
		slug: 'introducing-deltagram',
		title: 'Introducing Deltagram: Native Qt Speed Meets Chatmail Core',
		date: '2026-12-15',
		readTime: '3 min read',
		tag: 'Announcement',
		image: '/assets/screenshots/02_classic_group_webxdc.png',
		imageAlt: 'Deltagram Classic theme showing group chat, WebXDC card, and left profile rail',
		excerpt:
			'Why we paired Telegram Desktop’s C++/Qt interface with Chatmail Core to build a fast, decentralized, end-to-end encrypted desktop messenger.',
		body: `
Deltagram brings together two projects we love: the responsive native C++/Qt desktop experience of **Telegram Desktop** and the decentralized, privacy-first **Chatmail Core** messaging engine.

### Why Native Qt?
Modern desktop messengers often ship an entire browser runtime just to render a chat list. By building on Telegram Desktop's native Qt shell, Deltagram launches in a fraction of a second, scrolls smoothly at 60fps even with large chat histories, and stays light on memory across Linux, macOS, and Windows.

### Decentralized by Default
Under the hood, Deltagram runs \`deltachat-rpc-server\` directly against **Chatmail Core**. That means:
- **No phone number required** — create a profile in seconds via Chatmail, Madmail, QR invite, or your own IMAP/SMTP server.
- **Automatic Autocrypt / OpenPGP encryption** for end-to-end private chats and verified groups.
- **Zero Telegram server dependency** — Deltagram never speaks MTProto or contacts Telegram servers.

### What's Next
Deltagram is actively evolving as an experimental project. Check out the [Releases](/releases) page for the latest builds, or open an issue on [GitHub](https://github.com/omidz4t/deltagram) to share feedback.
`
	},
	{
		slug: 'webxdc-per-profile-themes-and-calls',
		title: 'WebXDC Mini-Apps, Per-Profile Themes & Encrypted Calls',
		date: '2026-12-12',
		readTime: '4 min read',
		tag: 'Features',
		image: '/assets/screenshots/14_webxdc_running_tinted.png',
		imageAlt: 'Live WebXDC mini-app running alongside Deltagram in Tinted dark theme',
		excerpt:
			'A closer look at running peer-to-peer WebXDC apps inside chats, giving every profile its own theme, and placing native encrypted calls.',
		body: `
Recent releases (**v0.7.0 – v0.12.0**) focused on bringing rich desktop capabilities to Chatmail profiles without sacrificing simplicity.

### Peer-to-Peer WebXDC Mini-Apps
WebXDC apps are self-contained HTML/JS bundles shared directly inside a chat. Scoreboards, polls, collaborative checklists, and turn-based games sync their state over encrypted Chatmail messages—no cloud backend, no tracking, and full offline resilience.

### Per-Profile Themes & Left Profile Rail
Many users keep separate profiles for work, community groups, and personal conversations. With the **left vertical profile rail**, unread counters, per-profile sync pause, and **independent themes** (Classic, Day, Tinted, Emerald Night), you can tell at a glance which profile you are replying from.

### Native Encrypted Calls
Starting in **v0.8.0**, Deltagram supports native Chatmail Core voice and video calls with dedicated call privacy controls and familiar desktop call screens.
`
	},
	{
		slug: 'encrypted-local-backups-and-madmail',
		title: 'Encrypted Local Backups & Instant Madmail Onboarding',
		date: '2026-12-10',
		readTime: '3 min read',
		tag: 'Guide',
		image: '/assets/screenshots/13_qr_invite_tinted.png',
		imageAlt: 'QR Invite Code dialog in Deltagram Tinted theme',
		excerpt:
			'How to back up your Chatmail profiles with a passphrase, onboard quickly with Madmail or proxies, and restore safely on a new machine.',
		body: `
Because Chatmail Core is decentralized, your device is the source of truth for your keys and message history. Keeping a local backup makes switching machines effortless.

### Exporting a Profile Backup
1. Open **Settings → Advanced → Export backup** on an unlocked Chatmail profile.
2. Pick a destination folder and optionally set a **backup passphrase** to protect the Core database and credentials.
3. Keep Deltagram open until export completes—the app will show the exact \`chatmail-backup-...\` folder path once done.

### Restoring on a Fresh Installation
On a new machine, choose **Chatmail → I Already Have a Profile → Restore from Backup**, select your archive, and enter your backup passphrase if set.

### Madmail & Proxy Support
In **v0.11.0**, we also added first-class **Madmail** and proxy setup directly into onboarding so you can connect reliably even on restricted networks.
`
	}
];

export function findPostBySlug(slug) {
	return posts.find((p) => p.slug === slug) || null;
}

export function renderPostBody(markdown, basePath = '') {
	const html = marked.parse(markdown || '', { gfm: true, breaks: false });
	if (!basePath) return html;
	return html.replace(/href="\/(releases|blog)/g, `href="${basePath}/$1`);
}
