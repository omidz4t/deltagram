<script>
	import { browser } from '$app/environment';
	import { base } from '$app/paths';
	import { page } from '$app/state';
	import repoMeta from '$lib/assets/repo.json';
	import '$lib/styles.css';

	let { children } = $props();

	let theme = $state('light');
	let mobileMenuOpen = $state(false);
	let starCount = $state(typeof repoMeta?.stars === 'number' ? repoMeta.stars : 0);

	$effect(() => {
		if (!browser) return;
		const current = document.documentElement.getAttribute('data-theme');
		if (current === 'light' || current === 'tinted' || current === 'night') {
			theme = current;
		}
	});

	function formatStars(count) {
		if (count >= 1000) {
			return `${(count / 1000).toFixed(1).replace(/\.0$/, '')}k`;
		}
		return String(count);
	}

	function setTheme(next) {
		theme = next;
		if (!browser) return;
		document.documentElement.setAttribute('data-theme', next);
		try {
			localStorage.setItem('deltagram-landing-theme', next);
		} catch (_) {}
	}

	const routePath = $derived(
		base && page.url.pathname.startsWith(base)
			? page.url.pathname.slice(base.length) || '/'
			: page.url.pathname
	);
	const isReleases = $derived(routePath.startsWith('/releases'));
	const isBlog = $derived(routePath.startsWith('/blog'));
	const isHome = $derived(routePath === '/');
</script>

<header class="tg-header" id="top">
	<div class="tg-header-inner">
		<div class="tg-nav-left">
			<a href="{base}/" class="tg-brand" aria-label="Deltagram Home">
				<img src="{base}/assets/logo.svg" alt="" class="tg-brand-logo" width="28" height="28" />
				<span class="tg-brand-name">Deltagram</span>
			</a>

			<nav class="tg-nav" aria-label="Primary">
				<a href="{base}/" class="tg-nav-link" class:is-active={isHome}>Home</a>
				<a href="{base}/#features" class="tg-nav-link">Features</a>
				<a href="{base}/#gallery" class="tg-nav-link">Screenshots</a>
				<a href="{base}/#download" class="tg-nav-link">Download</a>
				<a href="{base}/releases" class="tg-nav-link" class:is-active={isReleases}>Releases</a>
				<a href="{base}/blog" class="tg-nav-link" class:is-active={isBlog}>Blog</a>
				<a href="{base}/#faq" class="tg-nav-link">FAQ</a>
			</nav>
		</div>

		<div class="tg-nav-right">
			<div class="tg-theme-toggle" role="group" aria-label="Page theme">
				<button
					type="button"
					class="tg-theme-btn"
					class:is-active={theme === 'light'}
					onclick={() => setTheme('light')}
					title="Day theme"
					aria-label="Day theme"
				>
					<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
						<path d="M12 3v2.25m6.364.386-1.591 1.591M21 12h-2.25m-.386 6.364-1.591-1.591M12 18.75V21m-4.773-4.227-1.591 1.591M5.25 12H3m4.227-4.773L5.636 5.636M15.75 12a3.75 3.75 0 1 1-7.5 0 3.75 3.75 0 0 1 7.5 0Z" />
					</svg>
				</button>
				<button
					type="button"
					class="tg-theme-btn"
					class:is-active={theme === 'tinted'}
					onclick={() => setTheme('tinted')}
					title="Tinted theme"
					aria-label="Tinted theme"
				>
					<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
						<path d="M4.098 19.902a3.75 3.75 0 0 0 5.304 0l6.401-6.402M6.75 21A3.75 3.75 0 0 1 3 17.25V4.125C3 3.504 3.504 3 4.125 3h5.25c.621 0 1.125.504 1.125 1.125v4.072M6.75 21a3.75 3.75 0 0 0 3.75-3.75V8.197M6.75 21h13.125c.621 0 1.125-.504 1.125-1.125v-5.25c0-.621-.504-1.125-1.125-1.125h-4.072M10.5 8.197l2.88-2.88c.438-.439 1.15-.439 1.59 0l3.712 3.713c.44.44.44 1.152 0 1.59l-2.879 2.88M6.75 17.25h.008v.008H6.75v-.008Z" />
					</svg>
				</button>
				<button
					type="button"
					class="tg-theme-btn"
					class:is-active={theme === 'night'}
					onclick={() => setTheme('night')}
					title="Night theme"
					aria-label="Night theme"
				>
					<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
						<path d="M21.752 15.002A9.72 9.72 0 0 1 18 15.75c-5.385 0-9.75-4.365-9.75-9.75 0-1.33.266-2.597.748-3.752A9.753 9.753 0 0 0 3 11.25C3 16.635 7.365 21 12.75 21a9.753 9.753 0 0 0 9.002-5.998Z" />
					</svg>
				</button>
			</div>

			<a
				href="https://github.com/omidz4t/deltagram"
				class="tg-github-pill"
				target="_blank"
				rel="noopener noreferrer"
				aria-label="Star Deltagram on GitHub ({starCount} stars)"
				title="Star Deltagram on GitHub"
			>
				<svg viewBox="0 0 24 24" width="17" height="17" fill="currentColor" aria-hidden="true">
					<path d="M12 .5C5.65.5.5 5.65.5 12c0 5.08 3.29 9.39 7.86 10.91.58.11.79-.25.79-.56 0-.28-.01-1.02-.02-2-3.2.7-3.88-1.54-3.88-1.54-.52-1.33-1.28-1.69-1.28-1.69-1.05-.72.08-.7.08-.7 1.16.08 1.77 1.19 1.77 1.19 1.03 1.76 2.7 1.25 3.36.96.1-.75.4-1.25.73-1.54-2.55-.29-5.24-1.28-5.24-5.68 0-1.26.45-2.28 1.19-3.09-.12-.29-.52-1.46.11-3.05 0 0 .97-.31 3.17 1.18a11.03 11.03 0 0 1 5.77 0c2.2-1.49 3.17-1.18 3.17-1.18.63 1.59.23 2.76.11 3.05.74.81 1.19 1.83 1.19 3.09 0 4.41-2.69 5.39-5.26 5.67.41.36.78 1.06.78 2.13 0 1.54-.01 2.78-.01 3.16 0 .31.21.67.8.56A11.51 11.51 0 0 0 23.5 12C23.5 5.65 18.35.5 12 .5z" />
				</svg>
				<span class="tg-github-divider" aria-hidden="true"></span>
				<svg class="tg-github-star" viewBox="0 0 24 24" width="13" height="13" fill="currentColor" aria-hidden="true">
					<path fill-rule="evenodd" d="M10.788 3.21c.448-1.077 1.976-1.077 2.424 0l2.082 5.006 5.404.434c1.164.093 1.636 1.545.749 2.305l-4.117 3.527 1.257 5.273c.271 1.136-.964 2.033-1.96 1.425L12 18.354 7.373 21.18c-.996.608-2.231-.29-1.96-1.425l1.257-5.273-4.117-3.527c-.887-.76-.415-2.212.749-2.305l5.404-.434 2.082-5.005Z" clip-rule="evenodd" />
				</svg>
				<span class="tg-github-count">{formatStars(starCount)}</span>
			</a>

			<button
				type="button"
				class="tg-menu-toggle"
				aria-label="Toggle menu"
				aria-expanded={mobileMenuOpen}
				onclick={() => (mobileMenuOpen = !mobileMenuOpen)}
			>
				<svg viewBox="0 0 24 24" width="22" height="22" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
					<path d="M3.75 6.75h16.5M3.75 12h16.5m-16.5 5.25h16.5" />
				</svg>
			</button>
		</div>
	</div>

	{#if mobileMenuOpen}
		<nav class="tg-mobile-nav" aria-label="Mobile navigation">
			<a href="{base}/" class="tg-mobile-link" onclick={() => (mobileMenuOpen = false)}>Home</a>
			<a href="{base}/#features" class="tg-mobile-link" onclick={() => (mobileMenuOpen = false)}>Features</a>
			<a href="{base}/#gallery" class="tg-mobile-link" onclick={() => (mobileMenuOpen = false)}>Screenshots</a>
			<a href="{base}/#download" class="tg-mobile-link" onclick={() => (mobileMenuOpen = false)}>Download</a>
			<a href="{base}/releases" class="tg-mobile-link" onclick={() => (mobileMenuOpen = false)}>Releases</a>
			<a href="{base}/blog" class="tg-mobile-link" onclick={() => (mobileMenuOpen = false)}>Blog</a>
			<a href="{base}/#faq" class="tg-mobile-link" onclick={() => (mobileMenuOpen = false)}>FAQ</a>
			<a href="https://github.com/omidz4t/deltagram" class="tg-mobile-link" target="_blank" rel="noopener noreferrer">GitHub Source</a>
		</nav>
	{/if}
</header>

<main>
	{@render children()}
</main>

<footer class="tg-footer">
	<div class="tg-container tg-footer-grid">
		<div class="tg-footer-about">
			<div class="tg-footer-brand">
				<img src="{base}/assets/logo.svg" alt="" width="24" height="24" />
				<strong>Deltagram</strong>
			</div>
			<p>
				Native Qt desktop client combining Telegram Desktop with Chatmail Core. Free and open-source software under GPL-3.0-or-later.
			</p>
		</div>

		<div class="tg-footer-col">
			<h4>Product</h4>
			<ul>
				<li><a href="{base}/#features">Features</a></li>
				<li><a href="{base}/#themes">Themes</a></li>
				<li><a href="{base}/#gallery">Screenshots</a></li>
				<li><a href="{base}/blog">Blog</a></li>
				<li><a href="{base}/#faq">FAQ</a></li>
			</ul>
		</div>

		<div class="tg-footer-col">
			<h4>Download</h4>
			<ul>
				<li><a href="{base}/releases">All Releases</a></li>
				<li><a href="https://github.com/omidz4t/deltagram/releases/latest" target="_blank" rel="noopener noreferrer">Linux x86_64</a></li>
				<li><a href="https://github.com/omidz4t/deltagram/releases/latest" target="_blank" rel="noopener noreferrer">macOS</a></li>
				<li><a href="https://github.com/omidz4t/deltagram/releases/latest" target="_blank" rel="noopener noreferrer">Windows</a></li>
				<li><a href="{base}/#android">Android</a></li>
			</ul>
		</div>

		<div class="tg-footer-col">
			<h4>Developers</h4>
			<ul>
				<li><a href="https://github.com/omidz4t/deltagram" target="_blank" rel="noopener noreferrer">GitHub Source</a></li>
				<li><a href="https://github.com/omidz4t/deltagram/blob/main/docs/ARCHITECTURE-RECON.md" target="_blank" rel="noopener noreferrer">Architecture</a></li>
				<li><a href="https://github.com/omidz4t/deltagram/blob/main/docs/NIX.md" target="_blank" rel="noopener noreferrer">Build with Nix</a></li>
				<li><a href="https://github.com/chatmail/core" target="_blank" rel="noopener noreferrer">Chatmail Core</a></li>
			</ul>
		</div>
	</div>

	<div class="tg-container tg-footer-bottom">
		<span>Deltagram is an independent community project, not affiliated with Telegram FZ-LLC.</span>
		<a href="https://github.com/omidz4t/deltagram/blob/main/LICENSE" target="_blank" rel="noopener noreferrer">GPL-3.0 License</a>
	</div>
</footer>
