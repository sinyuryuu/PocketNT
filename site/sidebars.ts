import type {SidebarsConfig} from '@docusaurus/plugin-content-docs';

const sidebars: SidebarsConfig = {
  docs: [
    {type: 'category', label: 'Use it', collapsible: false, items: ['install', 'use', 'programs', 'windows-image']},
    {
      type: 'category', label: 'On computers', collapsible: false,
      items: [{type: 'doc', id: 'linux', label: 'Linux (beta)'}, {type: 'doc', id: 'macos', label: 'Mac (beta)'}],
    },
    {type: 'category', label: 'How it is made', collapsible: false, items: ['architecture', 'development', 'roadmap']},
    {type: 'category', label: 'Notes on parts of it', collapsed: true, items: ['hardware', 'user-boot', 'vulkan', 'usb-optical']},
  ],
};

export default sidebars;
