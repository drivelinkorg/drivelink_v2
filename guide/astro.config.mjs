import { defineConfig } from 'astro/config';
import { unified } from '@astrojs/markdown-remark';
import starlight from '@astrojs/starlight';
import rehypeEmptyHeaders from './src/markdown/empty-headers.mjs';
import rehypeThemedMermaid from './src/markdown/mermaid.mjs';

const buildData = process.env.DRIVELINK_GUIDE_BUILD_DATA;

export default defineConfig({
  site: 'https://drivelinkorg.github.io',
  base: '/drivelink_v2',
  trailingSlash: 'always',
  // The defaults before Astro 7 and Starlight 0.43, which the components are written for:
  // a line break between inline elements is a space, and scoped styles add no specificity.
  compressHTML: true,
  scopedStyleStrategy: 'where',
  markdown: {
    // Mermaid fences render at build time to inline SVG in Playwright's Chromium
    // (handbook/D-37). Runs before Starlight's Expressive Code, which would
    // otherwise take the fence as a code block.
    processor: unified({ rehypePlugins: [rehypeThemedMermaid, rehypeEmptyHeaders] }),
  },
  vite: {
    resolve: {
      alias: buildData
        ? [{ find: /^(?:\.{1,2}\/)+data\/generated\.json$/, replacement: buildData }]
        : [],
    },
  },
  integrations: [
    starlight({
      title: 'DriveLink',
      description:
        'ESP32-S3 motion control stack — self-describing firmware, desktop app, Linux agent, CLI, and ROS 2 integration.',
      logo: {
        light: './src/assets/drivelink-logo-light.png',
        dark: './src/assets/drivelink-logo-dark.png',
        alt: 'DriveLink',
      },
      favicon: '/favicon.png',
      social: [
        {
          icon: 'github',
          label: 'GitHub',
          href: 'https://github.com/drivelinkorg/drivelink_v2',
        },
      ],
      editLink: {
        baseUrl: 'https://github.com/drivelinkorg/drivelink_v2/edit/main/guide/',
      },
      customCss: [
        './src/styles/gui-tokens.css',
        './src/styles/diagram-font.css',
        './src/styles/custom.css',
      ],
      components: {
        Banner: './src/components/Banner.astro',
        Footer: './src/components/Footer.astro',
        PageTitle: './src/components/PageTitle.astro',
        Sidebar: './src/components/Sidebar.astro',
      },
      routeMiddleware: './src/routeData.ts',
      // One list for both sections: src/routeData.ts shows the Guide's groups on Guide
      // pages and the Handbook's (pages under handbook/) on Handbook pages.
      sidebar: [
        {
          label: 'Get DriveLink',
          items: [
            { label: 'Start here', slug: 'start' },
            { label: 'Downloads', slug: 'downloads' },
            { label: 'Install from apt', slug: 'apt' },
            { label: 'Choose a firmware image', slug: 'firmware-images' },
            { label: 'Flash in the browser', slug: 'flash' },
          ],
        },
        {
          label: 'Concepts',
          items: [
            { label: 'Firmware and serial', slug: 'concepts/firmware' },
            { label: 'Modules, instances, and loops', slug: 'concepts/modules' },
            { label: 'Pins, units, and planning', slug: 'concepts/pins' },
            { label: 'Actuators, encoders, and controllers', slug: 'concepts/control' },
            { label: 'IMU', slug: 'concepts/imu' },
            { label: 'Aux controller', slug: 'concepts/aux-controller', badge: { text: 'Incomplete', variant: 'caution' } },
            { label: 'Arming and faults', slug: 'concepts/safety' },
            { label: 'Saving and reverting', slug: 'concepts/saving' },
            { label: 'Agent, leases, and tokens', slug: 'concepts/agent' },
            { label: 'ROS 2 in five minutes', slug: 'concepts/ros' },
            { label: 'Wire protocol and self-description', slug: 'concepts/protocol' },
            { label: 'Glossary', slug: 'concepts/glossary' },
          ],
        },
        {
          label: 'PC Bench',
          items: [
            { label: 'Install the app', slug: 'pc/install' },
            { label: 'Connect and tour', slug: 'pc/connect' },
            { label: 'Wire the bench', slug: 'pc/wire' },
            { label: 'Build the layout', slug: 'pc/layout' },
            { label: 'Device settings', slug: 'pc/settings' },
            { label: 'Configure from a file', slug: 'pc/config' },
            { label: 'First spin', slug: 'pc/first-spin' },
            { label: 'Monitor', slug: 'pc/monitor' },
            { label: 'Tune and identify', slug: 'pc/tune' },
            { label: 'Add and calibrate the IMU', slug: 'pc/imu' },
            { label: 'Add and calibrate an RC servo', slug: 'pc/servo' },
            { label: 'Update firmware', slug: 'pc/update' },
          ],
        },
        {
          label: 'Pi Robot',
          items: [
            { label: 'Prepare the Raspberry Pi', slug: 'pi/prepare' },
            { label: 'Wire the Pi to the ESP', slug: 'pi/wire' },
            { label: 'Install the agent and add the device', slug: 'pi/agent' },
            { label: 'Connect the desktop app over the LAN', slug: 'pi/connect' },
            { label: 'Share the device safely', slug: 'pi/control' },
            { label: 'Upgrade or remove the agent', slug: 'pi/maintenance' },
          ],
        },
        {
          label: 'ROS 2 Robot',
          items: [
            { label: 'Install ROS 2 and DriveLink', slug: 'ros/install' },
            { label: 'Start the two-wheel example', slug: 'ros/example' },
            { label: 'Drive with the keyboard', slug: 'ros/drive' },
            { label: 'Describe your own robot', slug: 'ros/robot' },
            { label: 'Diagnose and recover the ROS drive', slug: 'ros/recover' },
          ],
        },
        {
          label: 'Reference',
          items: [
            { label: 'Reference build', slug: 'reference/bench' },
            { label: 'Supported boards', slug: 'reference/boards' },
            { label: 'STM32H723', slug: 'reference/h723' },
            { label: 'Module types and parameters', slug: 'reference/modules' },
            { label: 'Status, fault, and diagnostic codes', slug: 'reference/codes' },
            { label: 'Diagnostics and crash records', slug: 'reference/diagnostics' },
            { label: 'Desktop app screens', slug: 'reference/gui' },
            { label: 'Agent configuration, service, and network', slug: 'reference/agent' },
            { label: 'ROS 2 hardware and launch reference', slug: 'reference/ros' },
            { label: 'CLI (drivelink-cli)', slug: 'reference/cli' },
            { label: 'Virtual device (drivelink-vdev)', slug: 'reference/vdev' },
            { label: 'Packages, versions, and limits', slug: 'reference/packages' },
          ],
        },
        {
          label: 'Support',
          items: [
            { label: 'Troubleshooting and FAQ', slug: 'troubleshooting' },
            { label: 'About DriveLink', slug: 'about' },
          ],
        },
        // The Engineering Handbook, in reading order (handbook/D-15).
        {
          label: 'Start',
          items: [
            { label: 'Engineering Handbook', slug: 'handbook' },
            { label: 'How to read the handbook', slug: 'handbook/how-to-read' },
            { label: 'Glossary', slug: 'handbook/glossary' },
          ],
        },
        {
          label: 'Overview',
          items: [
            { label: 'DriveLink at a glance', slug: 'handbook/overview/at-a-glance' },
            { label: 'Architecture', slug: 'handbook/overview/architecture' },
            { label: 'How a command travels', slug: 'handbook/overview/command-path' },
            { label: 'Repository map', slug: 'handbook/overview/repository-map' },
          ],
        },
        {
          label: 'Firmware',
          items: [
            { label: 'Tasks and the loop tick', slug: 'handbook/firmware/execution-model' },
            { label: 'Modules and loops', slug: 'handbook/firmware/modules-and-loops' },
            { label: 'Start-up', slug: 'handbook/firmware/startup' },
            { label: 'Shutdown and restart', slug: 'handbook/firmware/shutdown-and-reboot' },
            { label: 'Changing settings', slug: 'handbook/firmware/configuration-changes' },
            { label: 'Saved configuration', slug: 'handbook/firmware/saved-configuration' },
            { label: 'How a SAVE survives power loss', slug: 'handbook/firmware/save-and-power-loss' },
            { label: 'Loop services', slug: 'handbook/firmware/loop-services' },
            { label: 'How tasks share data', slug: 'handbook/firmware/concurrency' },
            { label: 'Memory', slug: 'handbook/firmware/memory' },
            { label: 'Limits and measurements', slug: 'handbook/firmware/performance' },
            { label: 'Firmware updates', slug: 'handbook/firmware/firmware-updates' },
          ],
        },
        {
          label: 'Platforms',
          items: [
            { label: 'Platform comparison', slug: 'handbook/platforms/comparison' },
            { label: 'Hardware layers', slug: 'handbook/platforms/hardware-layers' },
            { label: 'ESP32-S3', slug: 'handbook/platforms/esp32s3' },
            { label: 'STM32H723', slug: 'handbook/platforms/stm32h723' },
            { label: 'Virtual device', slug: 'handbook/platforms/virtual-device' },
            { label: 'Aux controller', slug: 'handbook/platforms/aux-controller', badge: { text: 'Incomplete', variant: 'caution' } },
            { label: 'Pins and units', slug: 'handbook/platforms/pins' },
            { label: 'Images and memory', slug: 'handbook/platforms/images-and-memory' },
            { label: 'Third-party libraries', slug: 'handbook/platforms/vendor-libraries' },
          ],
        },
        {
          label: 'Communication',
          items: [
            { label: 'The layers of the wire', slug: 'handbook/communication/wire-layers' },
            { label: 'Self-description', slug: 'handbook/communication/self-description' },
            { label: 'Requests and replies', slug: 'handbook/communication/core-operations' },
            { label: 'Live data', slug: 'handbook/communication/live-data' },
            { label: 'Relating two clocks', slug: 'handbook/communication/time-sync' },
            { label: 'The aux link', slug: 'handbook/communication/aux-link' },
            { label: 'The agent protocol', slug: 'handbook/communication/agent-protocol' },
            { label: 'Firmware update messages', slug: 'handbook/communication/ota-protocol' },
            { label: 'Aux controller updates', slug: 'handbook/communication/aux-updates' },
            { label: 'Protocol reference', slug: 'handbook/communication/protocol-reference' },
          ],
        },
        {
          label: 'Configuration',
          items: [
            { label: 'How configuration works', slug: 'handbook/configuration/model' },
            { label: 'Settings reference', slug: 'handbook/configuration/settings' },
            { label: 'How a configuration is checked', slug: 'handbook/configuration/validation' },
            { label: 'Changing the host link safely', slug: 'handbook/configuration/link-trial' },
            { label: 'What each platform offers', slug: 'handbook/configuration/platform-availability' },
            { label: 'Host settings', slug: 'handbook/configuration/host-settings' },
            { label: 'Command-line options', slug: 'handbook/configuration/command-line-options' },
            { label: 'ROS 2 settings', slug: 'handbook/configuration/ros-settings' },
          ],
        },
        {
          label: 'Safety and diagnostics',
          items: [
            { label: 'Safety model', slug: 'handbook/safety/safety-model' },
            { label: 'State machines', slug: 'handbook/safety/state-machines' },
            { label: 'Faults and recovery', slug: 'handbook/safety/faults-and-recovery' },
            { label: 'Safe mode', slug: 'handbook/safety/safe-mode' },
            { label: 'Diagnostics', slug: 'handbook/safety/diagnostics' },
            { label: 'Troubleshooting by symptom', slug: 'handbook/safety/troubleshooting' },
          ],
        },
        {
          label: 'Host software',
          items: [
            { label: 'libdrivelink', slug: 'handbook/host/libdrivelink' },
            { label: 'When an answer is lost', slug: 'handbook/host/lost-answers' },
            { label: 'The agent and leases', slug: 'handbook/host/agent-and-leases' },
            { label: 'Command line tool', slug: 'handbook/host/cli' },
            { label: 'Desktop app', slug: 'handbook/host/desktop-app' },
            { label: 'ROS 2 plugin', slug: 'handbook/host/ros2' },
            { label: 'Using the virtual device', slug: 'handbook/host/using-the-virtual-device' },
          ],
        },
        {
          label: 'Testing and delivery',
          items: [
            { label: 'Test layers', slug: 'handbook/testing/test-layers' },
            { label: 'Automatic checks', slug: 'handbook/testing/ci' },
            { label: 'Hardware in the loop', slug: 'handbook/testing/hil', badge: { text: 'Incomplete', variant: 'caution' } },
            { label: 'Test fixture', slug: 'handbook/testing/fixture', badge: { text: 'Incomplete', variant: 'caution' } },
            { label: 'Code analysis', slug: 'handbook/testing/code-analysis' },
            { label: 'Duplication gate', slug: 'handbook/testing/duplication' },
            { label: 'Packaging', slug: 'handbook/testing/packaging', badge: { text: 'Incomplete', variant: 'caution' } },
            { label: 'Versions and releases', slug: 'handbook/testing/releases' },
            { label: 'Development tools', slug: 'handbook/testing/development-tools' },
          ],
        },
        {
          label: 'Decisions',
          items: [
            { label: 'Decision index', slug: 'handbook/decisions' },
            { label: 'The device describes itself', slug: 'handbook/decisions/self-describing-device' },
            { label: 'Definitions in YAML', slug: 'handbook/decisions/definitions-in-yaml' },
            { label: 'Loops are part of the layout', slug: 'handbook/decisions/loops-in-the-layout' },
            { label: 'Changes are staged', slug: 'handbook/decisions/staged-changes' },
            { label: 'Platforms, targets and boards', slug: 'handbook/decisions/layers-and-targets' },
            { label: 'No compatibility between protocol versions', slug: 'handbook/decisions/no-wire-compatibility' },
            { label: 'Board capabilities as shared data', slug: 'handbook/decisions/board-capabilities' },
            { label: 'Pins and units are explicit', slug: 'handbook/decisions/explicit-pins-and-units' },
            { label: 'Planning on the host', slug: 'handbook/decisions/host-planner' },
            { label: 'Two saved generations', slug: 'handbook/decisions/two-saved-generations' },
            { label: 'Link changes run as a trial', slug: 'handbook/decisions/link-trial' },
            { label: 'USB as a host link', slug: 'handbook/decisions/usb-host-link' },
            { label: 'Losing USB disarms at once', slug: 'handbook/decisions/usb-loss-disarms' },
            { label: 'How the STM32H723 runs the firmware', slug: 'handbook/decisions/stm32h723-runtime' },
            { label: 'Updates on the STM32H723', slug: 'handbook/decisions/stm32h723-updates' },
            { label: 'Outputs that share a timer', slug: 'handbook/decisions/shared-timers' },
            { label: 'No text console', slug: 'handbook/decisions/no-text-console' },
            { label: 'An image says what it is for', slug: 'handbook/decisions/image-identity' },
            { label: 'Three images for the ESP32-S3', slug: 'handbook/decisions/esp32s3-images' },
            { label: 'Motors on a second controller', slug: 'handbook/decisions/aux-controller' },
            { label: 'Aux firmware through the main controller', slug: 'handbook/decisions/aux-updates' },
            { label: 'One module type for I2C IMUs', slug: 'handbook/decisions/one-imu-type' },
            { label: 'Our own driver for the MPU6050', slug: 'handbook/decisions/mpu6050-driver' },
            { label: 'An agent owns the port on a robot', slug: 'handbook/decisions/agent-and-leases' },
            { label: 'The core as a virtual device', slug: 'handbook/decisions/virtual-device' },
            { label: 'A fixture measures the boards', slug: 'handbook/decisions/hil-fixture' },
            { label: 'Copied code needs a reason', slug: 'handbook/decisions/duplication-gate' },
            { label: 'One version for the repository', slug: 'handbook/decisions/one-version' },
            { label: 'Two documentation systems', slug: 'handbook/decisions/two-documentation-systems' },
          ],
        },
        {
          label: 'Project',
          items: [{ label: 'Work in progress', slug: 'handbook/work-in-progress' }],
        },
      ],
    }),
  ],
});
