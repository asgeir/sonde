// The Sonde website (design 0056): Astro Starlight, with Pagefind search, light and dark.
// The guides are ../docs, laid out into src/content/docs by ../tools/site.py (npm run pages);
// the home page and the demos are written here. Build: npm ci && npm run build.
import { defineConfig } from 'astro/config';
import starlight from '@astrojs/starlight';

// The site's path on its host: /sonde on GitHub Pages; docs.yml passes what Pages says.
const base = process.env.SONDE_SITE_BASE ?? '/sonde';

export default defineConfig({
	site: 'https://asgeir.github.io',
	base,
	trailingSlash: 'always',
	integrations: [
		starlight({
			title: 'Sonde',
			description:
				'An embeddable MCP server for Qt applications: an AI agent looks inside the running application and drives it.',
			social: [{ icon: 'github', label: 'GitHub', href: 'https://github.com/asgeir/sonde' }],
			editLink: { baseUrl: 'https://github.com/asgeir/sonde/edit/master/' },
			customCss: ['./src/styles/sonde.css'],
			sidebar: [
				{
					label: 'Start',
					items: [
						{ label: 'What Sonde is', link: '/' },
						{ label: 'The documentation', slug: 'docs' },
						{ label: 'Features', slug: 'docs/guide/features' },
						{ label: 'Using Sonde', slug: 'docs/guide/using' },
						{ label: 'For agents', slug: 'docs/guide/for-agents' },
					],
				},
				{
					label: 'Guides',
					items: [
						{ label: 'The tools', slug: 'docs/guide/tools' },
						{ label: 'QML windows', slug: 'docs/guide/qml-windows' },
						{ label: 'Repro scripts', slug: 'docs/guide/repro-scripts' },
						{ label: 'The agent loop', slug: 'docs/guide/agent-loop' },
						{ label: 'Containers', slug: 'docs/guide/containers' },
						{ label: 'Without Qt', slug: 'docs/guide/without-qt' },
						{ label: 'Release builds', slug: 'docs/guide/release' },
						{ label: 'Extending', slug: 'docs/guide/extending' },
						{ label: 'Ticket triage', slug: 'docs/guide/ticket-triage' },
						{ label: 'Feedback', slug: 'docs/guide/feedback' },
					],
				},
				{
					label: 'Walkthroughs',
					items: [
						{ label: 'The button that stopped working', slug: 'docs/examples/invisible-overlay' },
						{ label: 'The alarm that wouldn’t clear', slug: 'docs/examples/packet-lag' },
						{ label: 'From widgets to QML', slug: 'docs/examples/widgets-to-qml' },
						{ label: 'The commit that broke Place order', slug: 'docs/examples/commit-that-broke' },
						{ label: 'Field test: Wireshark', slug: 'docs/field-tests/wireshark' },
						{ label: 'Field test: KDE applications', slug: 'docs/field-tests/kde' },
						{ label: 'Field test: the tool list', slug: 'docs/field-tests/tool-list' },
					],
				},
				{
					label: 'Reference',
					items: [
						{ label: 'Reference', slug: 'docs/guide/reference' },
						{ label: 'API reference', link: '/api/', attrs: { target: '_self' } },
						{ label: 'Changelog', slug: 'changelog' },
					],
				},
				{
					label: 'Design',
					collapsed: true,
					items: [
						{ label: 'Design documents', slug: 'docs/design' },
						{ label: 'By number', collapsed: true, items: [{ autogenerate: { directory: 'docs/design' } }] },
					],
				},
				{
					label: 'Working on Sonde',
					collapsed: true,
					items: [
						{ label: 'How Sonde is made', slug: 'docs/guide/how-sonde-is-made' },
						{ label: 'How it works', slug: 'docs/guide/architecture' },
						{ label: 'Developing', slug: 'docs/guide/developing' },
						{ label: 'Reviewing', slug: 'docs/guide/reviewing' },
					],
				},
			],
		}),
	],
});
