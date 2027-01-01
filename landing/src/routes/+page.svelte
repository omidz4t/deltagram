<script>
	import { browser } from '$app/environment';
	import { base } from '$app/paths';
	import { tick } from 'svelte';
	import { fade, fly, scale } from 'svelte/transition';
	import { cubicOut } from 'svelte/easing';
	import { latestRelease, formatBytes, getPlatformDownloads } from '$lib/releases.js';
	import { posts } from '$lib/blog.js';

	const HERO_PREVIEWS = [
		{
			id: 'classic',
			label: 'Classic',
			swatchClass: 'tg-swatch-classic',
			src: '/assets/screenshots/02_classic_group_webxdc.png',
			alt: 'Deltagram Classic theme showing Gryffindor Common Room group chat, WebXDC card, and left profile rail',
			title: 'Classic Theme',
			desc: 'Group chat with live WebXDC card, reactions, and the left vertical profile rail.'
		},
		{
			id: 'day',
			label: 'Day Blue',
			swatchClass: 'tg-swatch-day',
			src: '/assets/screenshots/09_day_theme_prongs_wheezes.png',
			alt: 'Deltagram Day Blue theme showing a broadcast channel on the Prongs profile',
			title: 'Day Blue Theme',
			desc: "Crisp bright interface with Telegram's signature blue accents on a broadcast channel."
		},
		{
			id: 'tinted',
			label: 'Tinted',
			swatchClass: 'tg-swatch-tinted',
			src: '/assets/screenshots/12_tinted_theme_harry_group.png',
			alt: 'Deltagram Tinted dark-blue theme showing Gryffindor Common Room group chat',
			title: 'Tinted Theme',
			desc: 'Deep slate-blue dark mode designed for comfortable evening reading.'
		},
		{
			id: 'night',
			label: 'Emerald Night',
			swatchClass: 'tg-swatch-night',
			src: '/assets/screenshots/11_night_emerald_half_blood_prince.png',
			alt: 'Deltagram Emerald Night theme on Half-Blood Prince profile in a secret group',
			title: 'Emerald Night Theme',
			desc: 'High-contrast dark theme with per-profile emerald accent colors.'
		}
	];

	const GALLERY_ITEMS = [
		{
			id: 'media',
			label: 'Media & Voice',
			src: '/assets/screenshots/03_classic_hermione_media.png',
			alt: '1:1 direct message with photo, quoted reply, emoji reactions, and voice waveform',
			title: 'Rich Media, Replies & Voice Waveforms',
			desc: "Share photos, files, quoted replies, emoji reactions, and crisp voice messages with live waveform scrubbing — all rendered with Telegram Desktop's native Qt message bubbles."
		},
		{
			id: 'webxdc',
			label: 'Live WebXDC',
			src: '/assets/screenshots/14_webxdc_running_tinted.png',
			alt: 'Live Hogwarts House Cup WebXDC mini-app running alongside Deltagram',
			title: 'Live WebXDC Mini-Apps',
			desc: 'Launch sandboxed peer-to-peer apps right from any chat. Collaborate on scoreboards, polls, editors, or games with real-time updates synced over Chatmail — no external servers required.'
		},
		{
			id: 'calls',
			label: 'Encrypted Calls',
			src: '/assets/screenshots/16_call_screen_hermione.png',
			alt: 'Outgoing encrypted call screen in Deltagram',
			title: 'Encrypted Voice & Video Calls',
			desc: 'Place private calls directly from your Chatmail profiles with native Qt call controls and per-profile call privacy settings.'
		},
		{
			id: 'search',
			label: 'Global Search',
			src: '/assets/screenshots/15_search_results.png',
			alt: 'Global search across chats and message snippets in Deltagram',
			title: 'Instant Global Search',
			desc: 'Find any conversation, contact, or message snippet across your entire local history in milliseconds — with highlighted matches and active-profile scoping.'
		},
		{
			id: 'popout',
			label: 'Pop-Out Chat',
			src: '/assets/screenshots/17_popout_chat_window.png',
			alt: 'Pop-out standalone chat window alongside main Deltagram window',
			title: 'Pop-Out Chat Windows',
			desc: 'Detach any group or direct conversation into its own standalone desktop window so you can keep key discussions visible while working.'
		},
		{
			id: 'qr',
			label: 'QR Invites',
			src: '/assets/screenshots/13_qr_invite_tinted.png',
			alt: 'QR Invite Code dialog in Tinted dark theme',
			title: 'Instant QR Invite & Verification',
			desc: "Share your SecureJoin QR invite code or scan a contact's QR code to establish end-to-end verified chats without exchanging phone numbers."
		},
		{
			id: 'profiles',
			label: 'Multi-Profile',
			src: '/assets/screenshots/06_drawer_multi_profiles.png',
			alt: 'Navigation drawer showing multiple profiles with unread badges',
			title: 'Effortless Multi-Profile Switching',
			desc: 'Manage multiple Chatmail Core profiles side by side with unread counters, per-profile sync pause, quick drawer switching, and a persistent left profile rail.'
		}
	];

	const BUILD_CMD = 'git clone https://github.com/omidz4t/deltagram.git && cd deltagram && ./nix/develop.sh';

	let activePreviewId = $state('classic');
	let activeGalleryId = $state('media');
	let galleryDir = $state(1);
	let isAndroid = $state(false);
	let osLabel = $state('Get Deltagram for Linux');
	let copied = $state(false);
	let lightbox = $state(null);

	/* Sliding indicator refs & geometry */
	let previewTabEls = $state({});
	let previewIndicator = $state({ left: 0, top: 0, width: 0, height: 0, ready: false });

	let galleryTabEls = $state({});
	let galleryIndicator = $state({ left: 0, width: 0, ready: false });

	const activePreview = $derived(
		HERO_PREVIEWS.find((p) => p.id === activePreviewId) ?? HERO_PREVIEWS[0]
	);
	const activeGallery = $derived(
		GALLERY_ITEMS.find((g) => g.id === activeGalleryId) ?? GALLERY_ITEMS[0]
	);
	const latestTag = $derived(latestRelease?.tag_name || 'v0.12.0');
	const downloads = $derived(getPlatformDownloads(latestRelease));

	function updatePreviewIndicator() {
		const el = previewTabEls[activePreviewId];
		if (!el) return;
		previewIndicator = {
			left: el.offsetLeft,
			top: el.offsetTop,
			width: el.offsetWidth,
			height: el.offsetHeight,
			ready: true
		};
	}

	function updateGalleryIndicator() {
		const el = galleryTabEls[activeGalleryId];
		if (!el) return;
		galleryIndicator = {
			left: el.offsetLeft + 8,
			width: Math.max(0, el.offsetWidth - 16),
			ready: true
		};
	}

	function selectGallery(id) {
		const prevIdx = GALLERY_ITEMS.findIndex((g) => g.id === activeGalleryId);
		const nextIdx = GALLERY_ITEMS.findIndex((g) => g.id === id);
		galleryDir = nextIdx >= prevIdx ? 1 : -1;
		activeGalleryId = id;
	}

	$effect(() => {
		if (!browser) return;
		activePreviewId;
		tick().then(updatePreviewIndicator);
	});

	$effect(() => {
		if (!browser) return;
		activeGalleryId;
		tick().then(updateGalleryIndicator);
	});

	$effect(() => {
		if (!browser) return;
		const onResize = () => {
			updatePreviewIndicator();
			updateGalleryIndicator();
		};
		window.addEventListener('resize', onResize);
		if (document.fonts && document.fonts.ready) {
			document.fonts.ready.then(onResize);
		}
		return () => window.removeEventListener('resize', onResize);
	});

	$effect(() => {
		if (!browser) return;
		const ua = (navigator.userAgent || '').toLowerCase();
		const platform = (navigator.platform || '').toLowerCase();
		isAndroid = ua.includes('android');
		if (isAndroid) {
			osLabel = downloads.android ? 'Get Deltagram for Android' : 'Android build status';
		} else if (ua.includes('mac') || platform.includes('mac')) {
			osLabel = 'Get Deltagram for macOS';
		} else if (ua.includes('win') || platform.includes('win')) {
			osLabel = 'Get Deltagram for Windows';
		} else {
			osLabel = 'Get Deltagram for Linux';
		}
	});

	async function copyBuildCommand() {
		try {
			await navigator.clipboard.writeText(BUILD_CMD);
			copied = true;
			setTimeout(() => {
				copied = false;
			}, 1800);
		} catch (_) {}
	}

	function handleKeydown(e) {
		if (e.key === 'Escape' && lightbox) {
			lightbox = null;
		}
	}
</script>

<svelte:head>
	<title>Deltagram — Fast, Native Chatmail &amp; Delta Chat Desktop Client</title>
	<meta
		name="description"
		content="Deltagram is a native Qt desktop messaging client combining Telegram Desktop's speed and design with decentralized Chatmail Core."
	/>
</svelte:head>

<svelte:window onkeydown={handleKeydown} />

<!-- Hero Section -->
<section class="tg-hero">
	<div class="tg-container tg-hero-inner">
		<div class="tg-hero-logo-wrap">
			<img src="{base}/assets/logo.svg" alt="Deltagram logo" class="tg-hero-logo" width="124" height="124" />
		</div>

		<h1 class="tg-hero-title">Deltagram</h1>
		<p class="tg-hero-subtitle">
			A new era of decentralized desktop messaging.
			<span class="tg-hero-sub-break">
				Native Qt speed from <strong>Telegram Desktop</strong>, powered exclusively by <strong>Chatmail Core</strong> — no phone number, no central servers.
			</span>
		</p>

		<div class="tg-hero-actions">
			<a href={isAndroid ? '#android' : base + '/releases'} class="tg-btn-primary">
				<span class="tg-btn-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="20" height="20" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">
						<path d="M3 16.5v2.25A2.25 2.25 0 0 0 5.25 21h13.5A2.25 2.25 0 0 0 21 18.75V16.5M16.5 12 12 16.5m0 0L7.5 12m4.5 4.5V3" />
					</svg>
				</span>
				<span>{osLabel}</span>
			</a>

			<a href="#download" class="tg-btn-secondary">Show all platforms</a>
		</div>

		<div class="tg-hero-meta">
			<a href="{base}/releases" class="tg-meta-pill">{latestTag}</a>
			<span class="tg-meta-dot" aria-hidden="true">·</span>
			<span>GPL-3.0-or-later</span>
			<span class="tg-meta-dot" aria-hidden="true">·</span>
			<span>Linux · macOS · Windows</span>
			<span class="tg-meta-dot" aria-hidden="true">·</span>
			<span class="tg-meta-experimental" title="Features are actively evolving and not yet audited for production use">
				Experimental
			</span>
		</div>

		<!-- Interactive Theme Showcase -->
		<div class="tg-showcase" id="themes">
			<div class="tg-showcase-tabs" role="tablist" aria-label="Built-in app themes">
				{#if previewIndicator.ready}
					<span
						class="tg-pill-slider"
						aria-hidden="true"
						style="transform: translate3d({previewIndicator.left}px, {previewIndicator.top}px, 0); width: {previewIndicator.width}px; height: {previewIndicator.height}px;"
					></span>
				{/if}
				{#each HERO_PREVIEWS as item}
					<button
						type="button"
						class="tg-pill-tab tg-pill-tab-animated"
						class:is-active={activePreviewId === item.id}
						role="tab"
						aria-selected={activePreviewId === item.id}
						bind:this={previewTabEls[item.id]}
						onclick={() => (activePreviewId = item.id)}
					>
						<span class="tg-swatch {item.swatchClass}" aria-hidden="true"></span>
						{item.label}
					</button>
				{/each}
			</div>

			<figure class="tg-window-frame">
				<button
					type="button"
					class="tg-window-zoom"
					aria-label="View full-size screenshot"
					onclick={() => (lightbox = { src: `${base}${activePreview.src}`, caption: activePreview.alt })}
				>
					<div class="tg-media-stack">
						{#key activePreview.id}
							<img
								src="{base}{activePreview.src}"
								alt={activePreview.alt}
								width="1360"
								height="840"
								in:fade={{ duration: 240, easing: cubicOut }}
								out:fade={{ duration: 180, easing: cubicOut }}
							/>
						{/key}
					</div>
					<span class="tg-zoom-badge" aria-hidden="true">
						<svg viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">
							<path d="M3.75 3.75v4.5m0-4.5h4.5m-4.5 0L9 9M3.75 20.25v-4.5m0 4.5h4.5m-4.5 0L9 15M20.25 3.75h-4.5m4.5 0v4.5m0-4.5L15 9m5.25 11.25h-4.5m4.5 0v-4.5m0 4.5L15 15" />
						</svg>
						Inspect
					</span>
				</button>
				{#key activePreview.id}
					<figcaption class="tg-window-caption" in:fly={{ y: 6, duration: 220, easing: cubicOut }}>
						<strong>{activePreview.title}</strong> — {activePreview.desc}
					</figcaption>
				{/key}
			</figure>
		</div>
	</div>
</section>

<!-- Why Deltagram? 3x3 Feature Grid -->
<section class="tg-section tg-section-alt" id="features">
	<div class="tg-container">
		<h2 class="tg-section-title">Why switch to Deltagram?</h2>

		<div class="tg-feature-grid">
			<article class="tg-feature-card">
				<div class="tg-feature-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="24" height="24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
						<path d="m3.75 13.5 10.5-11.25L12 10.5h8.25L9.75 21.75 12 13.5H3.75Z" />
					</svg>
				</div>
				<h3>Native Qt Speed</h3>
				<p>
					Built directly on <strong>Telegram Desktop</strong> (C++/Qt) for instant launch, silky 60fps scrolling, and minimal RAM usage — no Electron overhead.
				</p>
			</article>

			<article class="tg-feature-card">
				<div class="tg-feature-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="24" height="24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
						<path d="M12 21a9.004 9.004 0 0 0 8.716-6.747M12 21a9.004 9.004 0 0 1-8.716-6.747M12 21c2.485 0 4.5-4.03 4.5-9S14.485 3 12 3m0 18c-2.485 0-4.5-4.03-4.5-9S9.515 3 12 3m0 0a8.997 8.997 0 0 1 7.843 4.582M12 3a8.997 8.997 0 0 0-7.843 4.582m15.686 0A11.953 11.953 0 0 1 12 10.5c-2.998 0-5.74-1.1-7.843-2.918m15.686 0A8.959 8.959 0 0 1 21 12c0 .778-.099 1.533-.284 2.253m0 0A17.919 17.919 0 0 1 12 16.5c-3.162 0-6.133-.815-8.716-2.247m0 0A9.015 9.015 0 0 1 3 12c0-1.605.42-3.113 1.157-4.418" />
					</svg>
				</div>
				<h3>Decentralized Chatmail</h3>
				<p>
					Create instant profiles via <strong>Chatmail</strong>, <strong>Madmail</strong>, QR invites, or your own IMAP/SMTP server with built-in proxy support — no phone number needed.
				</p>
			</article>

			<article class="tg-feature-card">
				<div class="tg-feature-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="24" height="24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
						<path d="M16.5 10.5V6.75a4.5 4.5 0 1 0-9 0v3.75m-.75 11.25h10.5a2.25 2.25 0 0 0 2.25-2.25v-6.75a2.25 2.25 0 0 0-2.25-2.25H6.75a2.25 2.25 0 0 0-2.25 2.25v6.75a2.25 2.25 0 0 0 2.25 2.25Z" />
					</svg>
				</div>
				<h3>Private by Design</h3>
				<p>
					Automatic <strong>Autocrypt / OpenPGP</strong> end-to-end encryption and QR SecureJoin verification handled natively by Chatmail Core.
				</p>
			</article>

			<article class="tg-feature-card">
				<div class="tg-feature-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="24" height="24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
						<path d="M13.5 16.875h3.375m0 0h3.375m-3.375 0V13.5m0 3.375v3.375M6 10.5h2.25a2.25 2.25 0 0 0 2.25-2.25V6a2.25 2.25 0 0 0-2.25-2.25H6A2.25 2.25 0 0 0 3.75 6v2.25A2.25 2.25 0 0 0 6 10.5Zm0 9.75h2.25A2.25 2.25 0 0 0 10.5 18v-2.25a2.25 2.25 0 0 0-2.25-2.25H6a2.25 2.25 0 0 0-2.25 2.25V18A2.25 2.25 0 0 0 6 20.25Zm9.75-9.75H18a2.25 2.25 0 0 0 2.25-2.25V6A2.25 2.25 0 0 0 18 3.75h-2.25A2.25 2.25 0 0 0 13.5 6v2.25a2.25 2.25 0 0 0 2.25 2.25Z" />
					</svg>
				</div>
				<h3>WebXDC Mini-Apps</h3>
				<p>
					Launch private peer-to-peer mini-apps — games, polls, editors, and live scoreboards — directly inside any chat without cloud servers.
				</p>
			</article>

			<article class="tg-feature-card">
				<div class="tg-feature-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="24" height="24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
						<path d="M18 18.72a9.094 9.094 0 0 0 3.741-.479 3 3 0 0 0-4.682-2.72m.94 3.198.001.031c0 .225-.012.447-.037.666A11.944 11.944 0 0 1 12 21c-2.17 0-4.207-.576-5.963-1.584A6.062 6.062 0 0 1 6 18.719m12 0a5.971 5.971 0 0 0-.941-3.197m0 0A5.995 5.995 0 0 0 12 12.75a5.995 5.995 0 0 0-5.058 2.772m0 0a3 3 0 0 0-4.681 2.72 8.986 8.986 0 0 0 3.74.477m.94-3.197a5.971 5.971 0 0 0-.94 3.197M15 6.75a3 3 0 1 1-6 0 3 3 0 0 1 6 0Zm6 3a2.25 2.25 0 1 1-4.5 0 2.25 2.25 0 0 1 4.5 0Zm-13.5 0a2.25 2.25 0 1 1-4.5 0 2.25 2.25 0 0 1 4.5 0Z" />
					</svg>
				</div>
				<h3>Multi-Profile Rail</h3>
				<p>
					Switch effortlessly between work, personal, and anonymous profiles with unread badges, per-profile sync pause, and a dedicated sidebar rail.
				</p>
			</article>

			<article class="tg-feature-card">
				<div class="tg-feature-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="24" height="24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
						<path d="M4.098 19.902a3.75 3.75 0 0 0 5.304 0l6.401-6.402M6.75 21A3.75 3.75 0 0 1 3 17.25V4.125C3 3.504 3.504 3 4.125 3h5.25c.621 0 1.125.504 1.125 1.125v4.072M6.75 21a3.75 3.75 0 0 0 3.75-3.75V8.197M6.75 21h13.125c.621 0 1.125-.504 1.125-1.125v-5.25c0-.621-.504-1.125-1.125-1.125h-4.072M10.5 8.197l2.88-2.88c.438-.439 1.15-.439 1.59 0l3.712 3.713c.44.44.44 1.152 0 1.59l-2.879 2.88M6.75 17.25h.008v.008H6.75v-.008Z" />
					</svg>
				</div>
				<h3>Per-Profile Themes</h3>
				<p>
					Give every profile its own visual identity with <strong>Classic</strong>, <strong>Day</strong>, <strong>Tinted</strong>, and <strong>Night</strong> themes plus custom accent colors.
				</p>
			</article>

			<article class="tg-feature-card">
				<div class="tg-feature-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="24" height="24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
						<path d="M2.25 6.75c0 8.284 6.716 15 15 15h2.25a2.25 2.25 0 0 0 2.25-2.25v-1.372c0-.516-.351-.966-.852-1.091l-4.423-1.106c-.44-.11-.902.055-1.173.417l-.97 1.293c-.282.376-.769.542-1.21.38a12.035 12.035 0 0 1-7.143-7.143c-.162-.441.004-.928.38-1.21l1.293-.97c.363-.271.527-.734.417-1.173L6.963 3.102a1.125 1.125 0 0 0-1.091-.852H4.5A2.25 2.25 0 0 0 2.25 4.5v2.25Z" />
					</svg>
				</div>
				<h3>Encrypted Calls</h3>
				<p>
					Place native voice and video calls with built-in call privacy controls, crystal-clear audio, and familiar Telegram call screens.
				</p>
			</article>

			<article class="tg-feature-card">
				<div class="tg-feature-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="24" height="24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
						<path d="M3 8.25V18a2.25 2.25 0 0 0 2.25 2.25h13.5A2.25 2.25 0 0 0 21 18V8.25m-18 0V6a2.25 2.25 0 0 1 2.25-2.25h13.5A2.25 2.25 0 0 1 21 6v2.25m-18 0h18M5.25 6h.008v.008H5.25V6ZM7.5 6h.008v.008H7.5V6Zm2.25 0h.008v.008H9.75V6Z" />
					</svg>
				</div>
				<h3>Pop-Out Windows</h3>
				<p>
					Pop any conversation into its own standalone window, search globally across chats, or resize down to a sleek single-column companion.
				</p>
			</article>

			<article class="tg-feature-card">
				<div class="tg-feature-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="24" height="24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
						<path d="M17.25 6.75 22.5 12l-5.25 5.25m-10.5 0L1.5 12l5.25-5.25m7.5-3-4.5 16.5" />
					</svg>
				</div>
				<h3>Open &amp; Portable</h3>
				<p>
					Free software under <strong>GPL-3.0-or-later</strong>. Shipped as a single portable Linux binary with reproducible Nix builds and encrypted local backups.
				</p>
			</article>
		</div>
	</div>
</section>

<!-- Interactive Feature Gallery -->
<section class="tg-section" id="gallery">
	<div class="tg-container">
		<h2 class="tg-section-title">Everything you expect from a modern desktop messenger</h2>
		<p class="tg-section-lead">
			Explore real screenshots captured from live Chatmail profiles on Deltagram. Click any screenshot to inspect it in full resolution.
		</p>

		<div class="tg-gallery-tabs" role="tablist" aria-label="Feature screenshots">
			{#each GALLERY_ITEMS as item}
				<button
					type="button"
					class="tg-tab-link tg-tab-link-animated"
					class:is-active={activeGalleryId === item.id}
					role="tab"
					aria-selected={activeGalleryId === item.id}
					bind:this={galleryTabEls[item.id]}
					onclick={() => selectGallery(item.id)}
				>
					{item.label}
				</button>
			{/each}
			{#if galleryIndicator.ready}
				<span
					class="tg-tab-underline"
					aria-hidden="true"
					style="transform: translate3d({galleryIndicator.left}px, 0, 0); width: {galleryIndicator.width}px;"
				></span>
			{/if}
		</div>

		<div class="tg-gallery-stage">
			<button
				type="button"
				class="tg-gallery-frame"
				aria-label="Open screenshot in fullscreen viewer"
				onclick={() => (lightbox = { src: `${base}${activeGallery.src}`, caption: activeGallery.alt })}
			>
				<div class="tg-media-stack">
					{#key activeGallery.id}
						<img
							src="{base}{activeGallery.src}"
							alt={activeGallery.alt}
							loading="lazy"
							in:fly={{ x: galleryDir * 24, duration: 260, easing: cubicOut }}
							out:fade={{ duration: 150, easing: cubicOut }}
						/>
					{/key}
				</div>
			</button>

			{#key activeGallery.id}
				<div class="tg-gallery-info" in:fly={{ x: galleryDir * 16, duration: 260, easing: cubicOut }}>
					<h3>{activeGallery.title}</h3>
					<p>{activeGallery.desc}</p>
					<a
						href="https://github.com/omidz4t/deltagram/blob/main/docs/SCREENSHOTS.md"
						class="tg-inline-link"
						target="_blank"
						rel="noopener noreferrer"
					>
						<span>Browse all 19 screenshots on GitHub</span>
						<svg class="tg-inline-icon" viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
							<path d="M13.5 4.5 21 12m0 0-7.5 7.5M21 12H3" />
						</svg>
					</a>
				</div>
			{/key}
		</div>
	</div>
</section>

<!-- Architecture: Chatmail Core + Native Qt -->
<section class="tg-section tg-section-alt">
	<div class="tg-container">
		<h2 class="tg-section-title">Decentralized at heart. Native by design.</h2>
		<p class="tg-section-lead">
			Deltagram pairs the Rust-powered Chatmail Core engine with Telegram Desktop's native C++/Qt interface — zero central servers, zero MTProto, and no Electron bloat.
		</p>

		<div class="tg-compare-grid">
			<div class="tg-compare-card">
				<div class="tg-compare-badge tg-badge-blue">Chatmail Core</div>
				<h3>Decentralized Messaging Engine</h3>
				<p class="tg-compare-desc">
					Instant, privacy-first messaging over standard encrypted email relays — no phone number, no central lock-in.
				</p>
				<ul class="tg-check-list">
					<li>Instant onboarding via Chatmail, Madmail, QR, or custom IMAP/SMTP</li>
					<li>Automatic end-to-end encryption (Autocrypt / OpenPGP)</li>
					<li>Sandboxed peer-to-peer WebXDC mini-apps right inside chats</li>
					<li>Broadcast channels, groups, reactions, and encrypted calls</li>
					<li>Passphrase-protected local profile backups &amp; per-profile sync pause</li>
				</ul>
			</div>

			<div class="tg-compare-card">
				<div class="tg-compare-badge tg-badge-neutral">Native Qt UI</div>
				<h3>Telegram Desktop Craftsmanship</h3>
				<p class="tg-compare-desc">
					Built on the battle-tested Telegram Desktop UI donor for effortless speed, fluidity, and desktop polish.
				</p>
				<ul class="tg-check-list">
					<li>Instant startup and silky 60fps scrolling with minimal memory use</li>
					<li>Left vertical profile rail with per-profile themes and accent colors</li>
					<li>Pop-out standalone chat windows and compact responsive layouts</li>
					<li>Native media viewer, voice waveform scrubbing, and global search</li>
					<li>Bundled single-file Linux binary with native XDG desktop integration</li>
				</ul>
			</div>
		</div>
	</div>
</section>

<!-- Download Section -->
<section class="tg-section" id="download">
	<div class="tg-container">
		<h2 class="tg-section-title">Get Deltagram</h2>
		<p class="tg-section-lead">
			Latest release: <a href="{base}/releases"><strong>{latestTag}</strong></a>. Prebuilt binaries are published on GitHub Releases, or build reproducibly from source with Nix.
		</p>

		<div class="tg-download-grid">
			<!-- Linux -->
			<div class="tg-download-card">
				<div class="tg-os-icon" aria-hidden="true">
					<!-- Simple Icons: Linux -->
					<svg viewBox="0 0 24 24" width="28" height="28" fill="currentColor">
						<path d="M12.504 0c-.155 0-.315.008-.48.021-4.226.333-3.105 4.807-3.17 6.298-.076 1.092-.3 1.953-1.05 3.02-.885 1.051-2.127 2.75-2.716 4.521-.278.832-.41 1.684-.287 2.489a.424.424 0 00-.11.135c-.26.268-.45.6-.663.839-.199.199-.485.267-.797.4-.313.136-.658.269-.864.68-.09.189-.136.394-.132.602 0 .199.027.4.055.536.058.399.116.728.04.97-.249.68-.28 1.145-.106 1.484.174.334.535.47.94.601.81.2 1.91.135 2.774.6.926.466 1.866.67 2.616.47.526-.116.97-.464 1.208-.946.587-.003 1.23-.269 2.26-.334.699-.058 1.574.267 2.577.2.025.134.063.198.114.333l.003.003c.391.778 1.113 1.132 1.884 1.071.771-.06 1.592-.536 2.257-1.306.631-.765 1.683-1.084 2.378-1.503.348-.199.629-.469.649-.853.023-.4-.2-.811-.714-1.376v-.097l-.003-.003c-.17-.2-.25-.535-.338-.926-.085-.401-.182-.786-.492-1.046h-.003c-.059-.054-.123-.067-.188-.135a.357.357 0 00-.19-.064c.431-1.278.264-2.55-.173-3.694-.533-1.41-1.465-2.638-2.175-3.483-.796-1.005-1.576-1.957-1.56-3.368.026-2.152.236-6.133-3.544-6.139z" />
					</svg>
				</div>
				<h3>Linux</h3>
				<p>
					Portable single-file binary with <strong class="tg-text-auto">built-in auto-updates</strong>.
				</p>

				{#if downloads.linux.portable}
					<a
						href={downloads.linux.portable.browser_download_url}
						class="tg-btn-card is-primary-card"
						target="_blank"
						rel="noopener noreferrer"
					>
						<span>Portable Binary</span>
						<span class="tg-badge-auto">Auto-update</span>
					</a>
				{:else}
					<a href="{base}/releases" class="tg-btn-card is-primary-card">Download for Linux</a>
				{/if}

				{#if downloads.linux.packages.length > 0}
					<div class="tg-pkg-chips">
						{#each downloads.linux.packages as pkg}
							<a
								href={pkg.asset.browser_download_url}
								class="tg-pkg-chip"
								target="_blank"
								rel="noopener noreferrer"
								title="{pkg.label} ({pkg.ext}) — No built-in auto-update"
							>
								<span>{pkg.id === 'deb' ? '.deb' : pkg.id === 'arch' ? 'Arch' : '.rpm'}</span>
							</a>
						{/each}
					</div>
					<span class="tg-card-footnote">
						<code>.deb</code>, Arch &amp; <code>.rpm</code> packages do not auto-update.
					</span>
				{/if}
			</div>

			<!-- macOS -->
			<div class="tg-download-card">
				<div class="tg-os-icon" aria-hidden="true">
					<!-- Simple Icons: Apple -->
					<svg viewBox="0 0 24 24" width="26" height="26" fill="currentColor">
						<path d="M12.152 6.896c-.948 0-2.415-1.078-3.96-1.04-2.04.027-3.91 1.183-4.961 3.014-2.117 3.675-.546 9.103 1.519 12.09 1.013 1.454 2.208 3.09 3.792 3.039 1.52-.065 2.09-.987 3.935-.987 1.831 0 2.35.987 3.96.948 1.637-.026 2.676-1.48 3.676-2.948 1.156-1.688 1.636-3.325 1.662-3.415-.039-.013-3.182-1.221-3.22-4.857-.026-3.04 2.48-4.494 2.597-4.559-1.429-2.09-3.623-2.324-4.39-2.376-2-.156-3.675 1.09-4.61 1.09zM15.53 3.83c.843-1.012 1.4-2.427 1.245-3.83-1.207.052-2.662.805-3.532 1.818-.78.896-1.454 2.338-1.273 3.714 1.338.104 2.715-.688 3.559-1.701" />
					</svg>
				</div>
				<h3>macOS</h3>
				<p>Native Apple Silicon disk image (<code>.dmg</code>) with native notifications and theming.</p>

				{#if downloads.macos.available}
					<a
						href={downloads.macos.asset.browser_download_url}
						class="tg-btn-card"
						target="_blank"
						rel="noopener noreferrer"
					>
						<span>Download .dmg ({downloads.macos.tag})</span>
					</a>
					<span class="tg-card-footnote">
						{formatBytes(downloads.macos.asset.size)} · Apple Silicon (arm64)
					</span>
				{:else}
					<a href="{base}/releases" class="tg-btn-card">View macOS Releases</a>
				{/if}
			</div>

			<!-- Windows -->
			<div class="tg-download-card">
				<div class="tg-os-icon" aria-hidden="true">
					<!-- Simple Icons: Windows -->
					<svg viewBox="0 0 24 24" width="24" height="24" fill="currentColor">
						<path d="M0,0H11.377V11.372H0ZM12.623,0H24V11.372H12.623ZM0,12.623H11.377V24H0Zm12.623,0H24V24H12.623" />
					</svg>
				</div>
				<h3>Windows</h3>
				<p>Native Win64 portable ZIP builds packaged via automated GitHub Actions releases.</p>

				{#if downloads.windows.available}
					<a
						href={downloads.windows.asset.browser_download_url}
						class="tg-btn-card"
						target="_blank"
						rel="noopener noreferrer"
					>
						<span>Download Win64 ({downloads.windows.tag})</span>
					</a>
					<span class="tg-card-footnote">
						{formatBytes(downloads.windows.asset.size)} · Windows x64
					</span>
				{:else}
					<a
						href={downloads.windows.releaseUrl}
						class="tg-btn-card"
						target="_blank"
						rel="noopener noreferrer"
					>
						<span>Windows CI Builds</span>
					</a>
					<span class="tg-card-footnote">Win64 portable ZIP via GitHub Actions</span>
				{/if}
			</div>

			<div class="tg-download-card" id="android">
				<div class="tg-os-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="28" height="28" fill="currentColor">
						<path fill-rule="evenodd" d="M1 18a11 11 0 0 1 22 0H1Zm6-4a1 1 0 1 0 2 0 1 1 0 0 0-2 0Zm8 0a1 1 0 1 0 2 0 1 1 0 0 0-2 0Z" />
						<path d="m5 4 3 5m11-5-3 5" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" />
					</svg>
				</div>
				<h3>Android</h3>
				<p>Install Deltagram on ARM64 phones and tablets using a signed APK.</p>
				{#if downloads.android}
					<a class="tg-btn-card" href={downloads.android.asset.browser_download_url}>
						Download APK ({downloads.android.tag.replace(/^android-/, '')})
					</a>
					<span class="tg-card-footnote">{formatBytes(downloads.android.asset.size)} · Android ARM64</span>
				{:else}
					<a class="tg-btn-card" href="https://github.com/omidz4t/deltagram/actions/workflows/release.yml">View Android builds</a>
					<span class="tg-card-footnote">No APK published yet</span>
				{/if}
			</div>
		</div>

		<div class="tg-code-box">
			<div class="tg-code-header">
				<span>Build from source with Nix</span>
				<button type="button" class="tg-copy-btn" onclick={copyBuildCommand}>
					{copied ? 'Copied!' : 'Copy'}
				</button>
			</div>
			<pre><code>{BUILD_CMD}</code></pre>
		</div>
	</div>
</section>

<!-- Latest from the Blog -->
<section class="tg-section tg-section-alt" id="blog">
	<div class="tg-container">
		<div class="tg-section-head-row">
			<div>
				<h2 class="tg-section-title" style="text-align: left; margin-bottom: 6px;">Latest from the Blog</h2>
				<p class="tg-section-sub-left">News, release highlights, and guides from the Deltagram project.</p>
			</div>
			<a href="{base}/blog" class="tg-inline-link">
				<span>View all posts</span>
				<svg class="tg-inline-icon" viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
					<path d="M13.5 4.5 21 12m0 0-7.5 7.5M21 12H3" />
				</svg>
			</a>
		</div>

		<div class="tg-blog-grid">
			{#each posts.slice(0, 3) as post}
				<article class="tg-blog-card">
					<a href="{base}/blog/{post.slug}" class="tg-blog-thumb">
						<img src="{base}{post.image}" alt={post.imageAlt} loading="lazy" />
					</a>
					<div class="tg-blog-body">
						<div class="tg-blog-meta">
							<span class="tg-meta-pill">{post.tag}</span>
							<time datetime={post.date}>{post.date}</time>
						</div>
						<h3 class="tg-blog-title">
							<a href="{base}/blog/{post.slug}">{post.title}</a>
						</h3>
						<p class="tg-blog-excerpt">{post.excerpt}</p>
					</div>
				</article>
			{/each}
		</div>
	</div>
</section>

<!-- FAQ Section -->
<section class="tg-section" id="faq">
	<div class="tg-container tg-faq-container">
		<h2 class="tg-section-title">Frequently Asked Questions</h2>

		<div class="tg-faq-list">
			<details class="tg-faq-item" open>
				<summary>
					<span>What is Deltagram?</span>
					<svg class="tg-faq-chevron" viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
						<path d="m19.5 8.25-7.5 7.5-7.5-7.5" />
					</svg>
				</summary>
				<p>
					Deltagram is an open-source native Qt desktop client that pairs the fast, polished UI of <strong>Telegram Desktop</strong> with <strong>Chatmail Core</strong> (the Rust messaging engine behind Delta Chat) for decentralized, end-to-end encrypted messaging.
				</p>
			</details>

			<details class="tg-faq-item">
				<summary>
					<span>Does Deltagram support Telegram accounts or connect to Telegram servers?</span>
					<svg class="tg-faq-chevron" viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
						<path d="m19.5 8.25-7.5 7.5-7.5-7.5" />
					</svg>
				</summary>
				<p>
					No. Deltagram is strictly a Chatmail / Delta Chat client and does not support Telegram accounts. All profiles communicate exclusively through standard encrypted email / Chatmail relays via <code>deltachat-rpc-server</code> and never contact Telegram servers.
				</p>
			</details>

			<details class="tg-faq-item">
				<summary>
					<span>Is Deltagram ready for production use?</span>
					<svg class="tg-faq-chevron" viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
						<path d="m19.5 8.25-7.5 7.5-7.5-7.5" />
					</svg>
				</summary>
				<p>
					Deltagram is currently an <strong>experimental project</strong> ({latestTag}). Features are actively evolving and have not yet undergone a formal third-party security audit. We recommend exporting local backups regularly for important Chatmail profiles.
				</p>
			</details>

			<details class="tg-faq-item">
				<summary>
					<span>How do backups work for Chatmail profiles?</span>
					<svg class="tg-faq-chevron" viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
						<path d="m19.5 8.25-7.5 7.5-7.5-7.5" />
					</svg>
				</summary>
				<p>
					Open <strong>Settings</strong>
					<svg class="tg-crumb-icon" viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m8.25 4.5 7.5 7.5-7.5 7.5" /></svg>
					<strong>Advanced</strong>
					<svg class="tg-crumb-icon" viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m8.25 4.5 7.5 7.5-7.5 7.5" /></svg>
					<strong>Export backup</strong> for any unlocked Chatmail profile. You can protect the exported database with a backup passphrase and later restore it on a fresh installation via <em>Chatmail</em>
					<svg class="tg-crumb-icon" viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m8.25 4.5 7.5 7.5-7.5 7.5" /></svg>
					<em>I Already Have a Profile</em>
					<svg class="tg-crumb-icon" viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m8.25 4.5 7.5 7.5-7.5 7.5" /></svg>
					<em>Restore from Backup</em>.
				</p>
			</details>

			<details class="tg-faq-item">
				<summary>
					<span>What license is Deltagram released under?</span>
					<svg class="tg-faq-chevron" viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
						<path d="m19.5 8.25-7.5 7.5-7.5-7.5" />
					</svg>
				</summary>
				<p>
					Deltagram is free software licensed under the <strong>GNU General Public License v3.0 or later (GPL-3.0-or-later)</strong>, deriving from Telegram Desktop and integrating Chatmail Core and ZXing under their respective open-source licenses.
				</p>
			</details>
		</div>
	</div>
</section>

<!-- Media Viewer Lightbox -->
{#if lightbox}
	<div class="tg-lightbox" role="dialog" aria-modal="true" aria-label="Screenshot viewer" transition:fade={{ duration: 160 }}>
		<button
			type="button"
			class="tg-lightbox-backdrop"
			aria-label="Close viewer"
			onclick={() => (lightbox = null)}
		></button>
		<div class="tg-lightbox-content" transition:scale={{ start: 0.94, duration: 200, easing: cubicOut }}>
			<button
				type="button"
				class="tg-lightbox-close"
				aria-label="Close viewer"
				onclick={() => (lightbox = null)}
			>
				<svg viewBox="0 0 24 24" width="20" height="20" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
					<path d="M6 18 18 6M6 6l12 12" />
				</svg>
			</button>
			<img src={lightbox.src} alt={lightbox.caption} />
			<p class="tg-lightbox-caption">{lightbox.caption}</p>
		</div>
	</div>
{/if}
