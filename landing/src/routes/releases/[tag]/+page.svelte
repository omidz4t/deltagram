<script>
	import { base } from '$app/paths';
	import PlatformDownloads from '$lib/components/PlatformDownloads.svelte';
	import {
		latestRelease,
		formatDate,
		formatBytes,
		getSortedAssets,
		renderReleaseBody
	} from '$lib/releases.js';

	let { data } = $props();
	const release = $derived(data.release);
	const isLatest = $derived(release.tag_name === latestRelease?.tag_name);
	const sortedAssets = $derived(getSortedAssets(release));
</script>

<svelte:head>
	<title>{release.tag_name} — Deltagram Releases</title>
	<meta name="description" content="Release notes and downloads for Deltagram {release.tag_name}." />
</svelte:head>

<section class="tg-rel-hero">
	<div class="tg-container tg-rel-container">
		<a href="{base}/releases" class="tg-rel-back">
			<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
				<path d="M10.5 19.5 3 12m0 0 7.5-7.5M3 12h18" />
			</svg>
			<span>All Releases</span>
		</a>

		<div class="tg-latest-badges">
			<span class="tg-meta-pill">{release.tag_name}</span>
			{#if isLatest}
				<span class="tg-latest-pill">Latest Release</span>
			{/if}
			<time class="tg-rel-date" datetime={formatDate(release.published_at)}>
				{formatDate(release.published_at)}
			</time>
		</div>

		<h1 class="tg-rel-title">
			{release.name && release.name !== release.tag_name
				? release.name
				: `Deltagram ${release.tag_name}`}
		</h1>

		<div class="tg-latest-actions" style="margin-top: 20px;">
			<a href={release.html_url} class="tg-btn-primary" target="_blank" rel="noopener noreferrer">
				<span>Open on GitHub</span>
				<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
					<path d="M13.5 6H5.25A2.25 2.25 0 0 0 3 8.25v10.5A2.25 2.25 0 0 0 5.25 21h10.5A2.25 2.25 0 0 0 18 18.75V10.5m-10.5 6L21 3m0 0h-5.25M21 3v5.25" />
				</svg>
			</a>
		</div>
	</div>
</section>

<section class="tg-section tg-section-alt tg-rel-section">
	<div class="tg-container tg-rel-container">
		<article class="tg-rel-card" style="margin-bottom: 20px;">
			<PlatformDownloads {release} />
		</article>

		<article class="tg-rel-card">
			<div class="tg-rel-markdown">
				{@html renderReleaseBody(release.body)}
			</div>

			{#if sortedAssets.length > 0}
				<div class="tg-latest-assets">
					<div class="tg-assets-label">All Release Files ({sortedAssets.length})</div>
					<div class="tg-assets-list">
						{#each sortedAssets as asset}
							<a
								class="tg-asset-link"
								href={asset.browser_download_url}
								target="_blank"
								rel="noopener noreferrer"
							>
								<span class="tg-asset-name">
									<svg viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
										<path d="M3 16.5v2.25A2.25 2.25 0 0 0 5.25 21h13.5A2.25 2.25 0 0 0 21 18.75V16.5M16.5 12 12 16.5m0 0L7.5 12m4.5 4.5V3" />
									</svg>
									<span>{asset.name}</span>
								</span>
								<span class="tg-dl-row-right">
									{#if asset.badge}
										<span
											class:tg-badge-auto={asset.badgeType === 'auto'}
											class:tg-badge-manual={asset.badgeType === 'manual'}
											class:tg-badge-ver={asset.badgeType === 'platform'}
										>
											{asset.badge}
										</span>
									{/if}
									{#if asset.size}
										<span class="tg-asset-size">{formatBytes(asset.size)}</span>
									{/if}
								</span>
							</a>
						{/each}
					</div>
				</div>
			{/if}
		</article>
	</div>
</section>
