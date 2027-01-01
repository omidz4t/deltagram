import { marked } from 'marked';
import snapshot from './assets/releases.json';

export const REPO_URL = 'https://github.com/omidz4t/deltagram';

const FALLBACK_RELEASES = [
	{
		tag_name: 'v0.12.0',
		name: 'v0.12.0',
		html_url: `${REPO_URL}/releases/tag/v0.12.0`,
		published_at: '2026-12-15T00:00:00Z',
		prerelease: false,
		body: [
			'### Features',
			'- **chat**: improve Webxdc info messages, chat list summaries, and reaction updates',
			'',
			'### Bug Fixes',
			'- **linux**: bundle and enable xdgdesktopportal platform theme',
			'- **voice**: fix short waveforms, preview painting, and ripple safety'
		].join('\n'),
		assets: []
	}
];

export const releases = Array.isArray(snapshot) && snapshot.length > 0 ? snapshot : FALLBACK_RELEASES;
export const latestRelease = releases.find((r) => !r.tag_name.startsWith('android-v')) ?? releases[0];

export function formatDate(iso) {
	if (!iso) return '';
	return String(iso).slice(0, 10);
}

export function formatBytes(bytes) {
	if (!bytes || bytes <= 0) return '';
	const units = ['B', 'KB', 'MB', 'GB'];
	let idx = 0;
	let val = bytes;
	while (val >= 1024 && idx < units.length - 1) {
		val /= 1024;
		idx++;
	}
	return `${val.toFixed(idx >= 2 ? 1 : 0)} ${units[idx]}`;
}

export function renderReleaseBody(body) {
	if (!body) return '<p>See GitHub release for details.</p>';
	return marked.parse(body, { gfm: true, breaks: false });
}

export function findReleaseByTag(tag) {
	return releases.find((r) => r.tag_name === tag) || null;
}

function isChecksumOrMeta(name) {
	const lower = name.toLowerCase();
	return (
		lower.endsWith('.sha256') ||
		lower.endsWith('.json') ||
		lower === 'sha256sums' ||
		lower.endsWith('.version') ||
		lower.includes('source.tar.gz') ||
		lower.endsWith('.stripped')
	);
}

function findAssetInRelease(release, predicate) {
	return (release?.assets || []).find((a) => !isChecksumOrMeta(a.name) && predicate(a.name.toLowerCase())) || null;
}

function findLatestAssetAcrossReleases(predicate, startRelease = null) {
	if (startRelease) {
		const hit = findAssetInRelease(startRelease, predicate);
		if (hit) {
			return { asset: hit, tag: startRelease.tag_name, fromLatest: true, releaseUrl: startRelease.html_url };
		}
	}
	for (const rel of releases) {
		const hit = findAssetInRelease(rel, predicate);
		if (hit) {
			return {
				asset: hit,
				tag: rel.tag_name,
				fromLatest: startRelease ? rel.tag_name === startRelease.tag_name : rel.tag_name === latestRelease?.tag_name,
				releaseUrl: rel.html_url
			};
		}
	}
	return null;
}

/**
 * Returns structured platform download entries for Linux (Portable + .deb + Arch + .rpm),
 * macOS (.dmg), Android (.apk), and Windows (.zip / .exe / .msi).
 * If macOS or Windows isn't attached to `release`, falls back to the newest available build
 * across all releases (or a clean GitHub Releases entry if not published yet).
 */
export function getPlatformDownloads(release = latestRelease) {
	const linuxPortable =
		findAssetInRelease(release, (n) => n === 'deltagram') ||
		findAssetInRelease(release, (n) => n.endsWith('-linux-x86_64.tar.gz'));
	const linuxTarball = findAssetInRelease(release, (n) => n.endsWith('-linux-x86_64.tar.gz'));
	const linuxDeb = findAssetInRelease(release, (n) => n.endsWith('.deb'));
	const linuxArch = findAssetInRelease(release, (n) => n.endsWith('.pkg.tar.zst'));
	const linuxRpm = findAssetInRelease(release, (n) => n.endsWith('.rpm'));

	const macMatch = findLatestAssetAcrossReleases((n) => n.endsWith('.dmg'), release);
	const winMatch = findLatestAssetAcrossReleases(
		(n) =>
			(n.endsWith('.zip') && (n.includes('win') || n.startsWith('deltagram-'))) ||
			n.endsWith('.exe') ||
			n.endsWith('.msi'),
		release
	);

	return {
		linux: {
			portable: linuxPortable,
			tarball: linuxTarball,
			packages: [
				linuxDeb && {
					id: 'deb',
					label: 'Debian / Ubuntu',
					ext: '.deb',
					asset: linuxDeb,
					autoUpdate: false
				},
				linuxArch && {
					id: 'arch',
					label: 'Arch Linux',
					ext: '.pkg.tar.zst',
					asset: linuxArch,
					autoUpdate: false
				},
				linuxRpm && {
					id: 'rpm',
					label: 'Fedora / openSUSE',
					ext: '.rpm',
					asset: linuxRpm,
					autoUpdate: false
				}
			].filter(Boolean)
		},
		macos: macMatch
			? {
					available: true,
					asset: macMatch.asset,
					tag: macMatch.tag,
					fromLatest: macMatch.fromLatest,
					releaseUrl: macMatch.releaseUrl
				}
			: {
					available: false,
					asset: null,
					tag: null,
					fromLatest: false,
					releaseUrl: `${REPO_URL}/releases`
				},
		android: findLatestAssetAcrossReleases((n) => n.startsWith('deltagram-') && n.endsWith('-arm64-v8a.apk')),
		windows: winMatch
			? {
					available: true,
					asset: winMatch.asset,
					tag: winMatch.tag,
					fromLatest: winMatch.fromLatest,
					releaseUrl: winMatch.releaseUrl
				}
			: {
					available: false,
					asset: null,
					tag: null,
					fromLatest: false,
					releaseUrl: `${REPO_URL}/actions/workflows/build.yml`
				}
	};
}

/**
 * Classifies and sorts all assets of a release so primary packages appear first
 * with clear human-readable labels and auto-update status.
 */
export function getSortedAssets(release) {
	const assets = release?.assets || [];
	const rank = (name) => {
		const n = name.toLowerCase();
		if (n === 'deltagram') return 1;
		if (n.endsWith('-linux-x86_64.tar.gz')) return 2;
		if (n.endsWith('.deb')) return 3;
		if (n.endsWith('.pkg.tar.zst')) return 4;
		if (n.endsWith('.rpm')) return 5;
		if (n.endsWith('.dmg')) return 6;
		if (n.endsWith('.exe') || n.endsWith('.msi') || (n.endsWith('.zip') && n.startsWith('deltagram-'))) return 7;
		if (n.endsWith('source.tar.gz')) return 8;
		if (n === 'sha256sums') return 9;
		return 10;
	};

	const metaFor = (name) => {
		const n = name.toLowerCase();
		if (n === 'deltagram') return { badge: 'Auto-update', badgeType: 'auto' };
		if (n.endsWith('-linux-x86_64.tar.gz')) return { badge: 'Portable · Auto-update', badgeType: 'auto' };
		if (n.endsWith('.deb')) return { badge: 'Debian / Ubuntu · No auto-update', badgeType: 'manual' };
		if (n.endsWith('.pkg.tar.zst')) return { badge: 'Arch Linux · No auto-update', badgeType: 'manual' };
		if (n.endsWith('.rpm')) return { badge: 'Fedora / RPM · No auto-update', badgeType: 'manual' };
		if (n.endsWith('.dmg')) return { badge: 'macOS Apple Silicon', badgeType: 'platform' };
		if (n.endsWith('.exe') || n.endsWith('.msi') || (n.endsWith('.zip') && n.startsWith('deltagram-'))) {
			return { badge: 'Windows x64', badgeType: 'platform' };
		}
		return { badge: null, badgeType: null };
	};

	return [...assets]
		.sort((a, b) => rank(a.name) - rank(b.name))
		.map((asset) => ({ ...asset, ...metaFor(asset.name) }));
}
