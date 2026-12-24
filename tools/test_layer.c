/* Creates an instance and a device as an application with the given engine name would, and checks that the layer only
 * stays in the way for vkd3d-proton with XMX set. usage: test_layer <engine> <passthrough 0|1> */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "test_layer: %s: failed: %s\n", argv[1], #x); return 1; } } while (0)

static int
has(const VkExtensionProperties *e, uint32_t n, const char *name)
{
   for (uint32_t i = 0; i < n; i++)
      if (!strcmp(e[i].extensionName, name))
         return 1;
   return 0;
}

int
main(int argc, char **argv)
{
   if (argc != 3)
      return 2;
   const int pass = atoi(argv[2]);
   VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, .pEngineName = argv[1], .apiVersion = VK_API_VERSION_1_3 };
   VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
   VkInstance inst;
   CHECK(vkCreateInstance(&ici, NULL, &inst) == VK_SUCCESS);
   uint32_t n = 1;
   VkPhysicalDevice phys;
   CHECK(vkEnumeratePhysicalDevices(inst, &n, &phys) >= 0 && n == 1);
   VkExtensionProperties ext[512];
   uint32_t ne = 512;
   CHECK(vkEnumerateDeviceExtensionProperties(phys, NULL, &ne, ext) == VK_SUCCESS);
   /* descriptor_buffer is one the layer hides from vkd3d-proton */
   const int buffer = has(ext, ne, "VK_EXT_descriptor_buffer");

   float prio = 1;
   VkDeviceQueueCreateInfo q = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio };
   VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &q };
   VkDevice dev;
   CHECK(vkCreateDevice(phys, &dci, NULL, &dev) == VK_SUCCESS);
   static const char *const cmds[] = { "vkCmdBindPipeline", "vkCmdBindDescriptorSets", "vkCmdPushConstants",
                                       "vkCmdDispatch", "vkCreateComputePipelines" };
   for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
      void *fn = (void *)vkGetDeviceProcAddr(dev, cmds[i]);
      Dl_info info;
      CHECK(fn && dladdr(fn, &info) && info.dli_fname);
      const int ours = strstr(info.dli_fname, "libVkLayer_xess_xmx") != NULL;
      CHECK(ours == !pass);
   }
   CHECK(pass ? buffer : !buffer);
   vkDestroyDevice(dev, NULL);
   vkDestroyInstance(inst, NULL);
   return 0;
}
