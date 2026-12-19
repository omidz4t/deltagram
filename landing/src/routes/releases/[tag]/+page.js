import { error } from '@sveltejs/kit';
import { releases, findReleaseByTag } from '$lib/releases.js';

export function entries() {
	return releases.map((release) => ({ tag: release.tag_name }));
}

export function load({ params }) {
	const release = findReleaseByTag(params.tag);
	if (!release) {
		error(404, `Release ${params.tag} not found`);
	}
	return { release };
}
