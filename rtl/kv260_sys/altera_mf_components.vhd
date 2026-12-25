-- altera_mf_components.vhd - VHDL component declarations binding to mister_compat_shims.sv
library ieee;
use ieee.std_logic_1164.all;

package altera_mf_components is
  component altsyncram
    generic (
      address_aclr_a                     : string  := "UNUSED";
      address_aclr_b                     : string  := "NONE";
      address_reg_b                      : string  := "CLOCK1";
      byte_size                          : natural := 8;
      byteena_aclr_a                     : string  := "UNUSED";
      byteena_aclr_b                     : string  := "NONE";
      byteena_reg_b                      : string  := "CLOCK1";
      clock_enable_core_a                : string  := "USE_INPUT_CLKEN";
      clock_enable_core_b                : string  := "USE_INPUT_CLKEN";
      clock_enable_input_a               : string  := "NORMAL";
      clock_enable_input_b               : string  := "NORMAL";
      clock_enable_output_a              : string  := "NORMAL";
      clock_enable_output_b              : string  := "NORMAL";
      indata_aclr_a                      : string  := "UNUSED";
      indata_aclr_b                      : string  := "NONE";
      indata_reg_b                       : string  := "CLOCK1";
      init_file                          : string  := "UNUSED";
      init_file_layout                   : string  := "PORT_A";
      intended_device_family             : string  := "Cyclone V";
      lpm_hint                           : string  := "UNUSED";
      lpm_type                           : string  := "altsyncram";
      maximum_depth                      : natural := 0;
      numwords_a                         : natural := 0;
      numwords_b                         : natural := 0;
      operation_mode                     : string  := "SINGLE_PORT";
      outdata_aclr_a                     : string  := "NONE";
      outdata_aclr_b                     : string  := "NONE";
      outdata_reg_a                      : string  := "UNREGISTERED";
      outdata_reg_b                      : string  := "UNREGISTERED";
      power_up_uninitialized             : string  := "FALSE";
      ram_block_type                     : string  := "AUTO";
      rdcontrol_aclr_b                   : string  := "NONE";
      rdcontrol_reg_b                    : string  := "CLOCK1";
      read_during_write_mode_mixed_ports : string  := "DONT_CARE";
      read_during_write_mode_port_a      : string  := "NEW_DATA_NO_NBE_READ";
      read_during_write_mode_port_b      : string  := "NEW_DATA_NO_NBE_READ";
      width_a                            : natural := 8;
      width_b                            : natural := 8;
      width_byteena_a                    : natural := 1;
      width_byteena_b                    : natural := 1;
      widthad_a                          : natural := 10;
      widthad_b                          : natural := 10;
      wrcontrol_aclr_a                   : string  := "UNUSED";
      wrcontrol_aclr_b                   : string  := "NONE";
      wrcontrol_wraddress_reg_b          : string  := "CLOCK1"
    );
    port (
      aclr0          : in  std_logic := '0';
      aclr1          : in  std_logic := '0';
      address_a      : in  std_logic_vector(widthad_a-1 downto 0);
      address_b      : in  std_logic_vector(widthad_b-1 downto 0) := (others => '0');
      addressstall_a : in  std_logic := '0';
      addressstall_b : in  std_logic := '0';
      byteena_a      : in  std_logic_vector(width_byteena_a-1 downto 0) := (others => '1');
      byteena_b      : in  std_logic_vector(width_byteena_b-1 downto 0) := (others => '1');
      clock0         : in  std_logic := '1';
      clock1         : in  std_logic := '1';
      clocken0       : in  std_logic := '1';
      clocken1       : in  std_logic := '1';
      clocken2       : in  std_logic := '1';
      clocken3       : in  std_logic := '1';
      data_a         : in  std_logic_vector(width_a-1 downto 0) := (others => '0');
      data_b         : in  std_logic_vector(width_b-1 downto 0) := (others => '0');
      eccstatus      : out std_logic_vector(1 downto 0);
      q_a            : out std_logic_vector(width_a-1 downto 0);
      q_b            : out std_logic_vector(width_b-1 downto 0);
      rden_a         : in  std_logic := '1';
      rden_b         : in  std_logic := '1';
      wren_a         : in  std_logic := '0';
      wren_b         : in  std_logic := '0'
    );
  end component;

  component altdpram
    generic (
      width                  : natural := 8;
      widthad                : natural := 6;
      numwords               : natural := 0;
      width_byteena          : natural := 1;
      indata_reg             : string  := "INCLOCK";
      indata_aclr            : string  := "OFF";
      wraddress_reg          : string  := "INCLOCK";
      wraddress_aclr         : string  := "OFF";
      wrcontrol_reg          : string  := "INCLOCK";
      wrcontrol_aclr         : string  := "OFF";
      rdaddress_reg          : string  := "UNREGISTERED";
      rdaddress_aclr         : string  := "OFF";
      rdcontrol_reg          : string  := "UNREGISTERED";
      rdcontrol_aclr         : string  := "OFF";
      outdata_reg            : string  := "UNREGISTERED";
      outdata_aclr           : string  := "OFF";
      ram_block_type         : string  := "MLAB";
      intended_device_family : string  := "Cyclone V";
      read_during_write_mode_mixed_ports : string  := "DONT_CARE";
      use_eab                            : string  := "ON";
      lpm_type               : string  := "altdpram";
      lpm_hint               : string  := "UNUSED"
    );
    port (
      inclock    : in  std_logic := '0';
      inclocken  : in  std_logic := '1';
      outclock   : in  std_logic := '0';
      outclocken : in  std_logic := '1';
      aclr           : in  std_logic := '0';
      sclr           : in  std_logic := '0';
      wren           : in  std_logic := '0';
      rden           : in  std_logic := '1';
      wraddressstall : in  std_logic := '0';
      rdaddressstall : in  std_logic := '0';
      wraddress      : in  std_logic_vector(widthad-1 downto 0);
      rdaddress  : in  std_logic_vector(widthad-1 downto 0);
      data       : in  std_logic_vector(width-1 downto 0);
      byteena    : in  std_logic_vector(width_byteena-1 downto 0) := (others => '1');
      q          : out std_logic_vector(width-1 downto 0)
    );
  end component;

  component scfifo
    generic (
      lpm_width               : natural := 8;
      lpm_numwords            : natural := 256;
      lpm_widthu              : natural := 8;
      lpm_showahead           : string  := "OFF";
      overflow_checking       : string  := "ON";
      underflow_checking      : string  := "ON";
      use_eab                 : string  := "ON";
      add_ram_output_register : string  := "OFF";
      almost_full_value       : natural := 0;
      almost_empty_value      : natural := 0;
      intended_device_family  : string  := "Cyclone V";
      lpm_type                : string  := "scfifo";
      lpm_hint                : string  := "UNUSED"
    );
    port (
      clock        : in  std_logic;
      aclr         : in  std_logic := '0';
      sclr         : in  std_logic := '0';
      wrreq        : in  std_logic;
      rdreq        : in  std_logic;
      data         : in  std_logic_vector(lpm_width-1 downto 0);
      q            : out std_logic_vector(lpm_width-1 downto 0);
      empty        : out std_logic;
      full         : out std_logic;
      almost_empty : out std_logic;
      almost_full  : out std_logic;
      usedw        : out std_logic_vector(lpm_widthu-1 downto 0)
    );
  end component;

  component dcfifo
    generic (
      lpm_width              : natural := 8;
      lpm_numwords           : natural := 256;
      lpm_widthu             : natural := 8;
      lpm_showahead          : string  := "OFF";
      overflow_checking      : string  := "ON";
      underflow_checking     : string  := "ON";
      use_eab                : string  := "ON";
      rdsync_delaypipe       : natural := 4;
      wrsync_delaypipe       : natural := 4;
      read_aclr_synch        : string  := "OFF";
      write_aclr_synch       : string  := "OFF";
      intended_device_family : string  := "Cyclone V";
      lpm_type               : string  := "dcfifo";
      lpm_hint               : string  := "UNUSED"
    );
    port (
      aclr    : in  std_logic := '0';
      wrclk   : in  std_logic;
      wrreq   : in  std_logic;
      data    : in  std_logic_vector(lpm_width-1 downto 0);
      wrfull  : out std_logic;
      wrempty : out std_logic;
      wrusedw : out std_logic_vector(lpm_widthu-1 downto 0);
      rdclk   : in  std_logic;
      rdreq   : in  std_logic;
      q       : out std_logic_vector(lpm_width-1 downto 0);
      rdempty : out std_logic;
      rdfull  : out std_logic;
      rdusedw : out std_logic_vector(lpm_widthu-1 downto 0)
    );
  end component;
end package;
