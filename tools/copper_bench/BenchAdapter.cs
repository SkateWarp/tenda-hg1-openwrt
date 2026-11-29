using System;
using System.Net.NetworkInformation;

internal static class BenchAdapter {
    static bool IsEthernet(NetworkInterface adapter) {
        switch (adapter.NetworkInterfaceType) {
            case NetworkInterfaceType.Ethernet:
            case NetworkInterfaceType.GigabitEthernet:
            case NetworkInterfaceType.FastEthernetT:
            case NetworkInterfaceType.FastEthernetFx:
                return true;
            default:
                return false;
        }
    }

    public static NetworkInterface Find(Guid selected) {
        return Array.Find(NetworkInterface.GetAllNetworkInterfaces(), item => {
            Guid key;
            return IsEthernet(item) && Guid.TryParse(item.Id, out key) && key == selected;
        });
    }

    public static int List() {
        foreach (NetworkInterface item in NetworkInterface.GetAllNetworkInterfaces()) {
            Guid key;
            if (IsEthernet(item) && Guid.TryParse(item.Id, out key))
                Console.WriteLine("{0:D}\t{1}\t{2}\t{3}", key, item.OperationalStatus, item.Name, item.Description);
        }
        return 0;
    }

    public static string DeviceName(Guid guid) {
        return @"\Device\NPF_" + guid.ToString("B").ToUpperInvariant();
    }
}
