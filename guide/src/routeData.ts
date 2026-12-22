import { defineRouteMiddleware } from '@astrojs/starlight/route-data';
import { sectionOf, sidebarOf } from './scripts/handbook';

// The Guide and the Handbook each show their own part of the sidebar in
// astro.config.mjs, and previous/next stay inside the section (handbook/D-43).
export const onRequest = defineRouteMiddleware((context) => {
  const route = context.locals.starlightRoute;
  const base = import.meta.env.BASE_URL;
  const section = sectionOf(context.url.pathname, base);
  route.sidebar = sidebarOf(route.sidebar, section, base);
  for (const side of ['prev', 'next'] as const) {
    const link = route.pagination[side];
    if (link && sectionOf(link.href, base).id !== section.id) route.pagination[side] = undefined;
  }
});
