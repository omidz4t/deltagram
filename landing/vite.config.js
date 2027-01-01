import { access, mkdir, writeFile } from 'node:fs/promises';
import { sveltekit } from '@sveltejs/kit/vite';
import { Features } from 'lightningcss';
import { defineConfig } from 'vite';

const REPO = 'omidz4t/deltagram';
const ASSETS_DIR = new URL('./src/lib/assets/', import.meta.url);
const RELEASES_PATH = new URL('./src/lib/assets/releases.json', import.meta.url);
const REPO_META_PATH = new URL('./src/lib/assets/repo.json', import.meta.url);

const githubHeaders = {
	Accept: 'application/vnd.github+json',
	'User-Agent': 'deltagram-landing-build'
};
const githubToken = process.env.GITHUB_TOKEN || process.env.GH_TOKEN;
if (githubToken) githubHeaders.Authorization = `Bearer ${githubToken}`;

async function syncRepoMetaSnapshot() {
	try {
		const response = await fetch(`https://api.github.com/repos/${REPO}`, {
			headers: githubHeaders
		});
		if (!response.ok) {
			throw new Error(`GitHub returned ${response.status}`);
		}
		const data = await response.json();
		const meta = {
			stars: typeof data.stargazers_count === 'number' ? data.stargazers_count : 0,
			forks: typeof data.forks_count === 'number' ? data.forks_count : 0,
			html_url: data.html_url || `https://github.com/${REPO}`
		};
		await writeFile(REPO_META_PATH, JSON.stringify(meta, null, 2));
	} catch (err) {
		try {
			await access(REPO_META_PATH);
			console.warn(`[deltagram-landing] Using existing repo.json snapshot (${err.message})`);
		} catch {
			await writeFile(
				REPO_META_PATH,
				JSON.stringify({ stars: 0, forks: 0, html_url: `https://github.com/${REPO}` }, null, 2)
			);
			console.warn(`[deltagram-landing] Could not fetch repo metadata (${err.message}); wrote fallback.`);
		}
	}
}

async function syncReleasesSnapshot() {
	try {
		const response = await fetch(`https://api.github.com/repos/${REPO}/releases?per_page=30`, {
			headers: githubHeaders
		});
		if (!response.ok) {
			throw new Error(`GitHub returned ${response.status}`);
		}
		const raw = await response.json();
		const releases = raw
			.filter((release) => !release.draft && !release.tag_name.startsWith('android-kit-'))
			.map((release) => ({
				tag_name: release.tag_name,
				name: release.name || release.tag_name,
				html_url: release.html_url,
				published_at: release.published_at,
				prerelease: Boolean(release.prerelease),
				body: release.body ?? '',
				assets: (release.assets || []).map(({ name, size, browser_download_url }) => ({
					name,
					size,
					browser_download_url
				}))
			}));
		await writeFile(RELEASES_PATH, JSON.stringify(releases, null, 2));
	} catch (err) {
		try {
			await access(RELEASES_PATH);
			console.warn(`[deltagram-landing] Using existing releases.json snapshot (${err.message})`);
		} catch {
			await writeFile(RELEASES_PATH, '[]');
			console.warn(`[deltagram-landing] Could not fetch releases (${err.message}); wrote empty snapshot.`);
		}
	}
}

await mkdir(ASSETS_DIR, { recursive: true });
await Promise.all([syncRepoMetaSnapshot(), syncReleasesSnapshot()]);

export default defineConfig({
	css: {
		transformer: 'lightningcss',
		lightningcss: {
			exclude: Features.LightDark
		}
	},
	build: {
		cssMinify: 'lightningcss'
	},
	server: {
		fs: {
			allow: ['..']
		}
	},
	plugins: [sveltekit()]
});
