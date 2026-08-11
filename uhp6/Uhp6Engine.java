import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetSocketAddress;
import java.net.SocketException;
import java.nio.ByteBuffer;

public class Uhp6Engine {

    private static native boolean onSignalReceived(byte[] data);

    private DatagramSocket remoteSocket;
    private DatagramSocket localSocket;
    private InetSocketAddress remoteAddr;
    private volatile boolean running;
    private volatile boolean forwardingStarted;

    private Thread remoteReceiverThread;
    private Thread localReceiverThread;

    public Uhp6Engine(int localPort, int listenPort, String remoteIp, int remotePort) throws Exception {
        this.remoteSocket = new DatagramSocket(localPort);
        this.remoteAddr = new InetSocketAddress(remoteIp, remotePort);
        this.localSocket = new DatagramSocket(listenPort, java.net.InetAddress.getLoopbackAddress());
        this.running = true;
        this.forwardingStarted = false;
    }

    public boolean sendSignal(byte[] data) {
        if (!running) return false;
        try {
            //Type=0x01
            ByteBuffer buffer = ByteBuffer.allocate(3 + data.length);
            buffer.put((byte) 0x01);
            buffer.putShort((short) data.length);
            buffer.put(data);
            DatagramPacket packet = new DatagramPacket(buffer.array(), buffer.position(), remoteAddr);
            remoteSocket.send(packet);
            return true;
        } catch (Exception e) {
            e.printStackTrace();
            return false;
        }
    }

    public synchronized void startForwarding() {
        if (forwardingStarted) {
            System.out.println("Forwarding already started, ignoring duplicate call.");
            return;
        }
        if (!running) {
            System.out.println("Engine is shutting down, cannot start forwarding.");
            return;
        }

        forwardingStarted = true;
        System.out.println("Forwarding started. Listening on 127.0.0.1:" + localSocket.getLocalPort());

        remoteReceiverThread = new Thread(this::remoteReceiveLoop);
        remoteReceiverThread.setDaemon(true);
        remoteReceiverThread.start();

        localReceiverThread = new Thread(this::localReceiveLoop);
        localReceiverThread.setDaemon(true);
        localReceiverThread.start();
    }

    public void shutdown() {
        running = false;
        if (remoteSocket != null) remoteSocket.close();
        if (localSocket != null) localSocket.close();
        if (remoteReceiverThread != null) remoteReceiverThread.interrupt();
        if (localReceiverThread != null) localReceiverThread.interrupt();
    }

    public boolean isForwarding() {
        return forwardingStarted;
    }

    private void remoteReceiveLoop() {
        byte[] buffer = new byte[65535];
        DatagramPacket packet = new DatagramPacket(buffer, buffer.length);
        while (running) {
            try {
                remoteSocket.receive(packet);
                ByteBuffer wrapped = ByteBuffer.wrap(packet.getData(), 0, packet.getLength());
                byte type = wrapped.get();
                short len = wrapped.getShort();
                byte[] payload = new byte[len];
                wrapped.get(payload);

                if (type == 0x01) {
                    onSignalReceived(payload);
                } else if (type == 0x02) {
                    if (forwardingStarted) {
                        DatagramPacket forwardPacket = new DatagramPacket(payload, payload.length,
                                java.net.InetAddress.getLoopbackAddress(), localSocket.getLocalPort());
                        localSocket.send(forwardPacket);
                    }
                }
            } catch (Exception e) {
                if (running) e.printStackTrace();
            }
        }
    }

    private void localReceiveLoop() {
        byte[] buffer = new byte[65535];
        DatagramPacket packet = new DatagramPacket(buffer, buffer.length);
        while (running && forwardingStarted) {
            try {
                localSocket.receive(packet);
                //Type=0x02
                ByteBuffer wrapped = ByteBuffer.allocate(3 + packet.getLength());
                wrapped.put((byte) 0x02);
                wrapped.putShort((short) packet.getLength());
                wrapped.put(packet.getData(), 0, packet.getLength());
                DatagramPacket outPacket = new DatagramPacket(wrapped.array(), wrapped.position(), remoteAddr);
                remoteSocket.send(outPacket);
            } catch (Exception e) {
                if (running) e.printStackTrace();
            }
        }
    }
}
