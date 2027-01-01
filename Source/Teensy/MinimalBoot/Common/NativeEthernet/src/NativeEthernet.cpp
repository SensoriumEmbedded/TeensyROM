/* Copyright 2018 Paul Stoffregen
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this
 * software and associated documentation files (the "Software"), to deal in the Software
 * without restriction, including without limitation the rights to use, copy, modify,
 * merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to the following
 * conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
 * PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
 * HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
 * OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
 * SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */

#include <Arduino.h>
#include <fnet.h>
#include "NativeEthernet.h"
#include "utility/NativeW5100.h"

IPAddress EthernetClass::_dnsServerAddress;
uint8_t* EthernetClass::stack_heap_ptr = NULL;
size_t EthernetClass::stack_heap_size = 0;
ssize_t EthernetClass::socket_size = 0;
uint8_t EthernetClass::socket_num = 0;
IntervalTimer EthernetClass::_fnet_poll;
volatile boolean EthernetClass::link_status = 0;
volatile bool EthernetClass::dhcp_requested = false;
volatile unsigned long EthernetClass::dhcp_response_timeout = 4000;
DMAMEM uint8_t** EthernetClass::socket_buf_receive;
DMAMEM uint16_t* EthernetClass::socket_buf_index;
DMAMEM uint8_t** EthernetClass::socket_buf_transmit;
DMAMEM uint16_t* EthernetClass::socket_buf_len;
DMAMEM uint16_t* EthernetClass::socket_port;
DMAMEM uint8_t** EthernetClass::socket_addr;
volatile fnet_socket_t* EthernetClass::socket_ptr;

void EthernetClass::setStackHeap(uint8_t* _stack_heap_ptr, size_t _stack_heap_size){
    if(stack_heap_ptr != NULL) return;
    stack_heap_ptr = _stack_heap_ptr;
    stack_heap_size = _stack_heap_size;
}

void EthernetClass::setStackHeap(size_t _stack_heap_size){
    if(stack_heap_ptr != NULL) return;
    stack_heap_size = _stack_heap_size;
}

void EthernetClass::setSocketSize(size_t _socket_size){
    if(socket_size != 0) return;
    socket_size = _socket_size;
}

void EthernetClass::setSocketNum(uint8_t _socket_num){
    if(socket_num != 0) return;
    if(_socket_num > FNET_CFG_SOCKET_MAX) socket_num = FNET_CFG_SOCKET_MAX;
    else socket_num = _socket_num;
}

FLASHMEM int EthernetClass::begin(uint8_t *mac, unsigned long timeout, unsigned long responseTimeout)
{
    unsigned long startMillis = millis();
    dhcp_response_timeout = responseTimeout;
    dhcp_requested = true;
    if(!fnet_netif_is_initialized(fnet_netif_get_default())){
        struct fnet_init_params     init_params;
        if(stack_heap_size == 0){
            stack_heap_size = FNET_STACK_HEAP_DEFAULT_SIZE;
        }
        if(stack_heap_ptr == NULL){
            stack_heap_ptr = new uint8_t[stack_heap_size];
        }
        if(socket_size == 0){
            socket_size = FNET_SOCKET_DEFAULT_SIZE;
        }
        if(socket_num == 0){
            socket_num = MAX_SOCK_NUM;
        }
        
        socket_buf_transmit = new uint8_t*[socket_num];
        socket_buf_receive = new uint8_t*[socket_num];
        socket_buf_len = new uint16_t[socket_num];
        socket_port = new uint16_t[socket_num];
        socket_addr = new uint8_t*[socket_num];
        socket_ptr = new fnet_socket_t[socket_num];
        socket_buf_index = new uint16_t[socket_num];
        // Zeroed: EthernetServer matches its port against every entry, and after end() the
        // block can come back holding the old ports.
        EthernetServer::server_port = new uint16_t[socket_num]();
#if FNET_CFG_TLS
        EthernetServer::tls_socket_ptr = new fnet_tls_socket_t[socket_num];
        EthernetServer::_tls = new bool[socket_num];
#endif
        
        for(uint8_t i = 0; i < socket_num; i++){
            socket_buf_transmit[i] = new uint8_t[socket_size];
            socket_buf_receive[i] = new uint8_t[socket_size];
            socket_addr[i] = new uint8_t[4];
            socket_ptr[i] = nullptr;
#if FNET_CFG_TLS
            EthernetServer::_tls[i] = false;
#endif
        }
        
        init_params.netheap_ptr = stack_heap_ptr;
        init_params.netheap_size = stack_heap_size;
        
        static const fnet_mutex_api_t teensy_mutex_api = {
            .mutex_init = teensy_mutex_init,
            .mutex_release = teensy_mutex_release,
            .mutex_lock = teensy_mutex_lock,
            .mutex_unlock = teensy_mutex_unlock,
        };
        static const fnet_timer_api_t timer_api = { //Setup millis timer
          .timer_get_ms = timer_get_ms,
          .timer_delay = 0,
        };
        /* Input parameters for FNET stack initialization */
        init_params.mutex_api = &teensy_mutex_api;
        init_params.timer_api = &timer_api;
        /* FNET Initialization */
        if (fnet_init(&init_params) != FNET_ERR) {
//          Serial.println("TCP/IP stack initialization is done.\n");
          /* You may use FNET stack API */
          /* Initialize networking interfaces using fnet_netif_init(). */
    //        Get current net interface.
          if(fnet_netif_init(FNET_CPU_ETH0_IF, mac, 6) != FNET_ERR){
//            Serial.println("netif Initialized");
            if(fnet_netif_get_default() == 0){
//              Serial.println("ERROR: Network Interface is not configurated!");
              return false;
            }
            else {
//              Serial.println("SUCCESS: Network Interface is configurated!");
              fnet_link_params_t link_params;
              link_params.netif_desc = fnet_netif_get_default();
              link_params.callback = link_callback;
              fnet_link_init(&link_params);
              _fnet_poll.begin(fnet_poll, FNET_POLL_TIME);
            }
          }
          else {
//            Serial.println("Error:netif initialization failed.\n");
            return false;
          }
        }
        else {
//          Serial.println("Error:TCP/IP stack initialization failed.\n");
          return false;
        }
    }
    else{
//        Serial.println("Error:TCP/IP stack already initialized.");
//        return true;
        // A link that is already up raises no link event, so after a static begin() nothing
        // else would start the client. IRQ_PIT runs link_callback, which may start it too.
        bool pitEnabled = NVIC_IS_ENABLED(IRQ_PIT);
        NVIC_DISABLE_IRQ(IRQ_PIT);
        if(link_status) start_dhcp(fnet_netif_get_default());
        if(pitEnabled) NVIC_ENABLE_IRQ(IRQ_PIT);
    }
    
    while(!fnet_dhcp_cln_is_enabled(fnet_dhcp_cln_get_by_netif(fnet_netif_get_default()))){
        //Wait for dhcp initialization
        if(millis() - startMillis >= timeout) return false;
    }
    
    struct fnet_dhcp_cln_options current_options;
    do {//Wait for IP Address
        fnet_dhcp_cln_get_options(fnet_dhcp_cln_get_by_netif(fnet_netif_get_default()), &current_options);
        if(millis() - startMillis >= timeout) return false;
        // FNET keeps the last lease in its client entry through a release, so after end() the
        // options hold an address before the interface does.
    } while (!current_options.ip_address.s_addr || !fnet_netif_get_ip4_addr(fnet_netif_get_default()));
    
    return true;
}

void EthernetClass::begin(uint8_t *mac, IPAddress ip)
{
	// Assume the DNS server will be the machine on the same network as the local IP
	// but with last octet being '1'
	IPAddress dns = ip;
	dns[3] = 1;
	begin(mac, ip, dns);
}

void EthernetClass::begin(uint8_t *mac, IPAddress ip, IPAddress dns)
{
	// Assume the gateway will be the machine on the same network as the local IP
	// but with last octet being '1'
	IPAddress gateway = ip;
	gateway[3] = 1;
	begin(mac, ip, dns, gateway);
}

void EthernetClass::begin(uint8_t *mac, IPAddress ip, IPAddress dns, IPAddress gateway)
{
	IPAddress subnet(255, 255, 255, 0);
	begin(mac, ip, dns, gateway, subnet);
}

FLASHMEM int EthernetClass::begin(uint8_t *mac, IPAddress ip, IPAddress dns, IPAddress gateway, IPAddress subnet, unsigned long timeout)
{
    unsigned long startMillis = millis();
    dhcp_requested = false;
    if(!fnet_netif_is_initialized(fnet_netif_get_default())){
        struct fnet_init_params     init_params;
        if(stack_heap_size == 0){
            stack_heap_size = FNET_STACK_HEAP_DEFAULT_SIZE;
        }
        if(stack_heap_ptr == NULL){
            stack_heap_ptr = new uint8_t[stack_heap_size];
        }
        if(socket_size == 0){
            socket_size = FNET_SOCKET_DEFAULT_SIZE;
        }
        if(socket_num == 0){
            socket_num = MAX_SOCK_NUM;
        }
        
        socket_buf_transmit = new uint8_t*[socket_num];
        socket_buf_receive = new uint8_t*[socket_num];
        socket_buf_len = new uint16_t[socket_num];
        socket_port = new uint16_t[socket_num];
        socket_addr = new uint8_t*[socket_num];
        socket_ptr = new fnet_socket_t[socket_num];
        socket_buf_index = new uint16_t[socket_num];
        // Zeroed: EthernetServer matches its port against every entry, and after end() the
        // block can come back holding the old ports.
        EthernetServer::server_port = new uint16_t[socket_num]();
#if FNET_CFG_TLS
        EthernetServer::tls_socket_ptr = new fnet_tls_socket_t[socket_num];
        EthernetServer::_tls = new bool[socket_num];
#endif
        
        for(uint8_t i = 0; i < socket_num; i++){
            socket_buf_transmit[i] = new uint8_t[socket_size];
            socket_buf_receive[i] = new uint8_t[socket_size];
            socket_addr[i] = new uint8_t[4];
            socket_ptr[i] = nullptr;
#if FNET_CFG_TLS
            EthernetServer::_tls[i] = false;
#endif
        }
        
        init_params.netheap_ptr = stack_heap_ptr;
        init_params.netheap_size = stack_heap_size;
    
        static const fnet_mutex_api_t teensy_mutex_api = {
            .mutex_init = teensy_mutex_init,
            .mutex_release = teensy_mutex_release,
            .mutex_lock = teensy_mutex_lock,
            .mutex_unlock = teensy_mutex_unlock,
        };
        static const fnet_timer_api_t timer_api = { //Setup millis timer
          .timer_get_ms = timer_get_ms,
          .timer_delay = 0,
        };
        /* Input parameters for FNET stack initialization */
        init_params.mutex_api = &teensy_mutex_api;
        init_params.timer_api = &timer_api;
        /* FNET Initialization */
        if (fnet_init(&init_params) != FNET_ERR) {
//          Serial.println("TCP/IP stack initialization is done.\n");
          /* You may use FNET stack API */
          /* Initialize networking interfaces using fnet_netif_init(). */
    //        Get current net interface.
          if(fnet_netif_init(FNET_CPU_ETH0_IF, mac, 6) != FNET_ERR){
//            Serial.println("netif Initialized");
            if(fnet_netif_get_default() == 0){
//              Serial.println("ERROR: Network Interface is not configurated!");
              return 0;
            }
            else {
//              Serial.println("SUCCESS: Network Interface is configurated!");
              fnet_link_params_t link_params;
              link_params.netif_desc = fnet_netif_get_default();
              link_params.callback = link_callback;
              fnet_link_init(&link_params);
              _fnet_poll.begin(fnet_poll, FNET_POLL_TIME);
            }
          }
          else {
//            Serial.println("Error:netif initialization failed.\n");
            return 0;
          }
        }
        else {
//          Serial.println("Error:TCP/IP stack initialization failed.\n");
          return 0;
        }
    }
    else{
//        Serial.println("Error:TCP/IP stack already initialized.");
//        return;
    }
    
    fnet_dhcp_cln_release(fnet_dhcp_cln_get_by_netif(fnet_netif_get_default()));
    fnet_netif_set_ip4_addr(fnet_netif_get_default(), ip, subnet);
    fnet_netif_set_ip4_gateway(fnet_netif_get_default(), gateway);
    fnet_netif_set_ip4_dns(fnet_netif_get_default(), dns);
    
    while(!link_status){
        if(millis() - startMillis >= timeout) return 0;
    }
    return 1;
}

// In a section of its own. The FLASHMEM functions of one file share a section, so the linker
// would keep end(), and the FNET release code it calls, in every image that calls begin().
__attribute__((section(".flashmem.EthernetClass_end"))) void EthernetClass::end()
{
    if(socket_ptr == NULL) return;

    _fnet_poll.end();

    fnet_netif_desc_t netif = fnet_netif_get_default();
    if(netif){
        // FNET keeps these two services' in-use flags outside its heap, so fnet_release() leaves
        // them set, and the next begin() would get no DHCP client and no link callback.
        fnet_dhcp_cln_release(fnet_dhcp_cln_get_by_netif(netif));
        fnet_link_release(fnet_link_get_by_netif(netif));
    }
    for(uint8_t s = 0; s < socket_num; s++){
        if(socket_ptr[s] != nullptr) socketClose(s);
    }

    fnet_release();
    // fnet_release() leaves the IP and ARP event entries in its interrupt table, and they
    // live in the heap freed below. A late ENET interrupt would walk them.
    fnet_isr_init();

    for(uint8_t s = 0; s < socket_num; s++){
        delete[] socket_buf_transmit[s];
        delete[] socket_buf_receive[s];
        delete[] socket_addr[s];
    }
    delete[] socket_buf_transmit;
    delete[] socket_buf_receive;
    delete[] socket_buf_len;
    delete[] socket_port;
    delete[] socket_addr;
    delete[] socket_ptr;
    delete[] socket_buf_index;
    delete[] EthernetServer::server_port;
#if FNET_CFG_TLS
    delete[] EthernetServer::tls_socket_ptr;
    delete[] EthernetServer::_tls;
#endif
    delete[] stack_heap_ptr;
    socket_ptr = NULL;
    stack_heap_ptr = NULL;
    socket_num = 0; // every client, server and UDP call checks its socket index against this first
    link_status = 0;
}

void EthernetClass::init(uint8_t sspin)
{
	
}

EthernetLinkStatus EthernetClass::linkStatus()
{
	switch ((uint8_t)link_status) {
		case 0:  return LinkOFF;
		case 1: return LinkON;
		default:       return Unknown;
	}
}

EthernetHardwareStatus EthernetClass::hardwareStatus()
{
    return EthernetW5500;
}

int EthernetClass::maintain()
{
	return 0; //DHCP already maintained
}


void EthernetClass::MACAddress(uint8_t *mac_address)
{
    fnet_netif_get_hw_addr(fnet_netif_get_default(), mac_address, 6);
}

IPAddress EthernetClass::localIP()
{
	return IPAddress(fnet_netif_get_ip4_addr(fnet_netif_get_default()));
}

IPAddress EthernetClass::subnetMask()
{
	return IPAddress(fnet_netif_get_ip4_subnet_mask(fnet_netif_get_default()));
}

IPAddress EthernetClass::gatewayIP()
{
	return IPAddress(fnet_netif_get_ip4_gateway(fnet_netif_get_default()));
}

IPAddress EthernetClass::dhcpServerIP()
{
    struct fnet_dhcp_cln_options current_options;
    fnet_dhcp_cln_get_options(fnet_dhcp_cln_get_by_netif(fnet_netif_get_default()), &current_options);
    
    return IPAddress(current_options.dhcp_server.s_addr);
}

void EthernetClass::setMACAddress(const uint8_t *mac_address)
{
	fnet_netif_set_hw_addr(fnet_netif_get_default(), (fnet_uint8_t*)mac_address, 6);
}

void EthernetClass::setLocalIP(const IPAddress local_ip)
{
    fnet_netif_set_ip4_addr(fnet_netif_get_default(), *const_cast<IPAddress*>(&local_ip), subnetMask());
}

void EthernetClass::setSubnetMask(const IPAddress subnet)
{
	fnet_netif_set_ip4_addr(fnet_netif_get_default(), localIP(), *const_cast<IPAddress*>(&subnet));
}

void EthernetClass::setGatewayIP(const IPAddress gateway)
{
	fnet_netif_set_ip4_gateway(fnet_netif_get_default(), *const_cast<IPAddress*>(&gateway));
}

void EthernetClass::setDnsServerIP(const IPAddress dns_server)
{
    fnet_netif_set_ip4_dns(fnet_netif_get_default(), *const_cast<IPAddress*>(&dns_server));
}

void EthernetClass::setRetransmissionTimeout(uint16_t milliseconds)
{
	//Not needed, probably
}

void EthernetClass::setRetransmissionCount(uint8_t num)
{
	//Not needed, probably
}



fnet_return_t EthernetClass::teensy_mutex_init(fnet_mutex_t *mutex) {
  return FNET_OK;
}

void EthernetClass::teensy_mutex_release(fnet_mutex_t *mutex) {
}

void EthernetClass::teensy_mutex_lock(fnet_mutex_t *mutex) {
}

void EthernetClass::teensy_mutex_unlock(fnet_mutex_t *mutex) {
}

fnet_time_t EthernetClass::timer_get_ms(void){ //Used for multi-thread version
    fnet_time_t result;
    result =  millis();
    return result;
}

void EthernetClass::link_callback(fnet_netif_desc_t netif, fnet_bool_t connected, void *callback_param){
//  Serial.println(connected ? "Link Connected!" : "Link Disconnected!");
  link_status = connected;
  if(connected){
//    Serial.println("Initialising Services!");
//    init_services(netif);
    if(dhcp_requested){
//       Serial.println("Initializing DHCP");
       start_dhcp(netif);
    }
      
  }
  else{
//    Serial.println("Releasing Services!");
//    release_services(netif);
    fnet_dhcp_cln_release(fnet_dhcp_cln_get_by_netif(netif));
  }
}

// Called from the PIT ISR (link_callback), so it stays out of FLASHMEM. fnet_dhcp_cln_init()
// refuses a second client on the same interface.
void EthernetClass::start_dhcp(fnet_netif_desc_t netif){
    static fnet_dhcp_cln_params_t dhcp_params; //DHCP intialization parameters
    dhcp_params.netif = netif;
    // Enable DHCP client.
    fnet_dhcp_cln_desc_t dhcp_desc = fnet_dhcp_cln_init(&dhcp_params);
    if(dhcp_desc){
      fnet_dhcp_cln_set_response_timeout(dhcp_desc, dhcp_response_timeout);
        /*Register DHCP event handler callbacks.*/
//       fnet_dhcp_cln_set_callback_updated(dhcp_desc, dhcp_cln_callback_updated, NULL);
//       fnet_dhcp_cln_set_callback_discover(dhcp_desc, dhcp_cln_callback_updated, NULL);
//      Serial.println("DHCP initialization done!");
    }
    else{
//      Serial.println("ERROR: DHCP initialization failed!");
    }
}

void EthernetClass::dhcp_cln_callback_updated(fnet_dhcp_cln_desc_t _dhcp_desc, fnet_netif_desc_t netif, void *p) { //Called when DHCP updates
  struct fnet_dhcp_cln_options current_options;
  fnet_dhcp_cln_get_options(_dhcp_desc, &current_options);
  
  uint8_t *ip = (uint8_t*)&current_options.ip_address.s_addr;
  Serial.print("IPAddress: ");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.println((uint8_t)*ip);

  ip = (uint8_t*)&current_options.netmask.s_addr;
  Serial.print("SubnetMask: ");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.println((uint8_t)*ip);

  ip = (uint8_t*)&current_options.gateway.s_addr;
  Serial.print("Gateway: ");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.println((uint8_t)*ip);

  ip = (uint8_t*)&current_options.dhcp_server.s_addr;
  Serial.print("DHCPServer: ");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.print((uint8_t)*ip++);
  Serial.print(".");
  Serial.println((uint8_t)*ip);

  
  Serial.print("State: ");
  Serial.println(fnet_dhcp_cln_get_state(_dhcp_desc));
  Serial.println();
  Serial.println();

  

}




EthernetClass Ethernet;
