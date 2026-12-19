<script>
	import { base } from '$app/paths';
	import { posts } from '$lib/blog.js';
</script>

<svelte:head>
	<title>Blog — Deltagram</title>
	<meta
		name="description"
		content="News, release deep-dives, and guides from the Deltagram desktop client project."
	/>
</svelte:head>

<section class="tg-rel-hero">
	<div class="tg-container tg-rel-container">
		<div class="tg-rel-eyebrow">
			<!-- Heroicons: newspaper -->
			<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
				<path d="M12 7.5h1.5m-1.5 3h1.5m-7.5 3h7.5m-7.5 3h7.5m3-9h3.375c.621 0 1.125.504 1.125 1.125V18a2.25 2.25 0 0 1-2.25 2.25M16.5 7.5V18a2.25 2.25 0 0 0 2.25 2.25M16.5 7.5V4.875c0-.621-.504-1.125-1.125-1.125H4.125C3.504 3.75 3 4.254 3 4.875V18a2.25 2.25 0 0 0 2.25 2.25h13.5M6 7.5h3v3H6v-3Z" />
			</svg>
			<span>Deltagram Blog</span>
		</div>

		<h1 class="tg-rel-title">News &amp; Updates</h1>
		<p class="tg-rel-subtitle">
			Architecture notes, feature deep-dives, and practical guides for decentralized desktop messaging with Deltagram.
		</p>
	</div>
</section>

<section class="tg-section tg-section-alt tg-rel-section">
	<div class="tg-container">
		<div class="tg-blog-grid">
			{#each posts as post}
				<article class="tg-blog-card">
					<a href="{base}/blog/{post.slug}" class="tg-blog-thumb">
						<img src="{base}{post.image}" alt={post.imageAlt} loading="lazy" />
					</a>
					<div class="tg-blog-body">
						<div class="tg-blog-meta">
							<span class="tg-meta-pill">{post.tag}</span>
							<time datetime={post.date}>{post.date}</time>
							<span aria-hidden="true">·</span>
							<span>{post.readTime}</span>
						</div>
						<h2 class="tg-blog-title">
							<a href="{base}/blog/{post.slug}">{post.title}</a>
						</h2>
						<p class="tg-blog-excerpt">{post.excerpt}</p>
						<a href="{base}/blog/{post.slug}" class="tg-inline-link">
							<span>Read article</span>
							<svg class="tg-inline-icon" viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
								<path d="M13.5 4.5 21 12m0 0-7.5 7.5M21 12H3" />
							</svg>
						</a>
					</div>
				</article>
			{/each}
		</div>
	</div>
</section>
