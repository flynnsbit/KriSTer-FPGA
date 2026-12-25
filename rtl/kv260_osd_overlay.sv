`timescale 1ns / 1ps
// Reusable MiSTer-style 40x16 PL OSD text overlay compositor for KV260 1080p60 cores.
// - 40x16 character cell SDP BRAM (640 x 16b, clk_sys write / clk_dp read)
// - Built-in 8x8 ASCII 32..127 font ROM, scaled 3x (24x24 px/char -> 960x384 text area)
// - Centered over 1920x1080 (box X=460..1459, Y=328..751; text X=480..1439, Y=348..731)
// - 2-cycle read pipeline aligned with kv260_video_out's 2-cycle URAM read (zero added latency)
// - Bit-exact passthrough when osd_ctrl[0] == 0
module kv260_osd_overlay (
	input         clk_sys,
	/* verilator lint_off UNUSEDSIGNAL */
	input         rst_sys,
	/* verilator lint_on UNUSEDSIGNAL */
	input         osd_wr_en,
	input  [9:0]  osd_wr_addr,   // 0..639 (row*40 + col)
	input  [15:0] osd_wr_data,   // [7:0]=ASCII char, [15:8]=attr
	input  [7:0]  osd_ctrl,      // [0]=en, [4:1]=hi_row, [5]=hi_en, [7:6]=alpha_mode

	input         clk_dp,
	input         rst_dp,
	input  [11:0] hcnt,
	input  [10:0] vcnt,
	input         h_last,
	input         v_last,
	input  [7:0]  in_r,
	input  [7:0]  in_g,
	input  [7:0]  in_b,
	output [7:0]  out_r,
	output [7:0]  out_g,
	output [7:0]  out_b
);
	localparam [11:0] BOX_X0  = 12'd460;
	localparam [11:0] BOX_X1  = 12'd1459;
	localparam [10:0] BOX_Y0  = 11'd328;
	localparam [10:0] BOX_Y1  = 11'd751;
	localparam [11:0] TEXT_X0 = 12'd480;
	localparam [11:0] TEXT_X1 = 12'd1439;
	localparam [10:0] TEXT_Y0 = 11'd348;
	localparam [10:0] TEXT_Y1 = 11'd731;

	// CDC for osd_ctrl into clk_dp
	(* ASYNC_REG = "TRUE" *) reg [7:0] ctrl_s1, ctrl_s2;
	always @(posedge clk_dp) begin
		if (rst_dp) begin
			ctrl_s1 <= 8'd0;
			ctrl_s2 <= 8'd0;
		end else begin
			ctrl_s1 <= osd_ctrl;
			ctrl_s2 <= ctrl_s1;
		end
	end
	wire       osd_en    = ctrl_s2[0];
	wire [3:0] hi_row    = ctrl_s2[4:1];
	wire       hi_en     = ctrl_s2[5];
	wire [1:0] alpha_mod = ctrl_s2[7:6];

	// 40x16 character cell SDP BRAM (1024x16 -> 1x RAMB18E2)
	(* ram_style = "block" *) reg [15:0] osd_mem [0:1023];
	integer mi;
	initial for (mi = 0; mi < 1024; mi = mi + 1) osd_mem[mi] = 16'h0020;

	always @(posedge clk_sys) begin
		if (osd_wr_en) osd_mem[osd_wr_addr] <= osd_wr_data;
	end

	// Built-in 8x8 font ROM (96 chars x 8 rows = 768 bytes, padded to 1024)
	(* rom_style = "block" *) reg [7:0] font_rom [0:1023];
	integer fi;
	initial begin
		for (fi = 0; fi < 1024; fi = fi + 1) font_rom[fi] = 8'h00;
		font_rom[10'd0]=8'h00; font_rom[10'd1]=8'h00; font_rom[10'd2]=8'h00; font_rom[10'd3]=8'h00; font_rom[10'd4]=8'h00; font_rom[10'd5]=8'h00; font_rom[10'd6]=8'h00; font_rom[10'd7]=8'h00;
		font_rom[10'd8]=8'h18; font_rom[10'd9]=8'h3c; font_rom[10'd10]=8'h3c; font_rom[10'd11]=8'h18; font_rom[10'd12]=8'h18; font_rom[10'd13]=8'h00; font_rom[10'd14]=8'h18; font_rom[10'd15]=8'h00;
		font_rom[10'd16]=8'h36; font_rom[10'd17]=8'h36; font_rom[10'd18]=8'h00; font_rom[10'd19]=8'h00; font_rom[10'd20]=8'h00; font_rom[10'd21]=8'h00; font_rom[10'd22]=8'h00; font_rom[10'd23]=8'h00;
		font_rom[10'd24]=8'h36; font_rom[10'd25]=8'h36; font_rom[10'd26]=8'h7f; font_rom[10'd27]=8'h36; font_rom[10'd28]=8'h7f; font_rom[10'd29]=8'h36; font_rom[10'd30]=8'h36; font_rom[10'd31]=8'h00;
		font_rom[10'd32]=8'h0c; font_rom[10'd33]=8'h3e; font_rom[10'd34]=8'h03; font_rom[10'd35]=8'h1e; font_rom[10'd36]=8'h30; font_rom[10'd37]=8'h1f; font_rom[10'd38]=8'h0c; font_rom[10'd39]=8'h00;
		font_rom[10'd40]=8'h00; font_rom[10'd41]=8'h63; font_rom[10'd42]=8'h33; font_rom[10'd43]=8'h18; font_rom[10'd44]=8'h0c; font_rom[10'd45]=8'h66; font_rom[10'd46]=8'h63; font_rom[10'd47]=8'h00;
		font_rom[10'd48]=8'h1c; font_rom[10'd49]=8'h36; font_rom[10'd50]=8'h1c; font_rom[10'd51]=8'h6e; font_rom[10'd52]=8'h3b; font_rom[10'd53]=8'h33; font_rom[10'd54]=8'h6e; font_rom[10'd55]=8'h00;
		font_rom[10'd56]=8'h06; font_rom[10'd57]=8'h06; font_rom[10'd58]=8'h03; font_rom[10'd59]=8'h00; font_rom[10'd60]=8'h00; font_rom[10'd61]=8'h00; font_rom[10'd62]=8'h00; font_rom[10'd63]=8'h00;
		font_rom[10'd64]=8'h18; font_rom[10'd65]=8'h0c; font_rom[10'd66]=8'h06; font_rom[10'd67]=8'h06; font_rom[10'd68]=8'h06; font_rom[10'd69]=8'h0c; font_rom[10'd70]=8'h18; font_rom[10'd71]=8'h00;
		font_rom[10'd72]=8'h06; font_rom[10'd73]=8'h0c; font_rom[10'd74]=8'h18; font_rom[10'd75]=8'h18; font_rom[10'd76]=8'h18; font_rom[10'd77]=8'h0c; font_rom[10'd78]=8'h06; font_rom[10'd79]=8'h00;
		font_rom[10'd80]=8'h00; font_rom[10'd81]=8'h66; font_rom[10'd82]=8'h3c; font_rom[10'd83]=8'hff; font_rom[10'd84]=8'h3c; font_rom[10'd85]=8'h66; font_rom[10'd86]=8'h00; font_rom[10'd87]=8'h00;
		font_rom[10'd88]=8'h00; font_rom[10'd89]=8'h0c; font_rom[10'd90]=8'h0c; font_rom[10'd91]=8'h3f; font_rom[10'd92]=8'h0c; font_rom[10'd93]=8'h0c; font_rom[10'd94]=8'h00; font_rom[10'd95]=8'h00;
		font_rom[10'd96]=8'h00; font_rom[10'd97]=8'h00; font_rom[10'd98]=8'h00; font_rom[10'd99]=8'h00; font_rom[10'd100]=8'h00; font_rom[10'd101]=8'h0c; font_rom[10'd102]=8'h0c; font_rom[10'd103]=8'h06;
		font_rom[10'd104]=8'h00; font_rom[10'd105]=8'h00; font_rom[10'd106]=8'h00; font_rom[10'd107]=8'h3f; font_rom[10'd108]=8'h00; font_rom[10'd109]=8'h00; font_rom[10'd110]=8'h00; font_rom[10'd111]=8'h00;
		font_rom[10'd112]=8'h00; font_rom[10'd113]=8'h00; font_rom[10'd114]=8'h00; font_rom[10'd115]=8'h00; font_rom[10'd116]=8'h00; font_rom[10'd117]=8'h0c; font_rom[10'd118]=8'h0c; font_rom[10'd119]=8'h00;
		font_rom[10'd120]=8'h60; font_rom[10'd121]=8'h30; font_rom[10'd122]=8'h18; font_rom[10'd123]=8'h0c; font_rom[10'd124]=8'h06; font_rom[10'd125]=8'h03; font_rom[10'd126]=8'h01; font_rom[10'd127]=8'h00;
		font_rom[10'd128]=8'h3e; font_rom[10'd129]=8'h63; font_rom[10'd130]=8'h73; font_rom[10'd131]=8'h7b; font_rom[10'd132]=8'h6f; font_rom[10'd133]=8'h67; font_rom[10'd134]=8'h3e; font_rom[10'd135]=8'h00;
		font_rom[10'd136]=8'h0c; font_rom[10'd137]=8'h0e; font_rom[10'd138]=8'h0c; font_rom[10'd139]=8'h0c; font_rom[10'd140]=8'h0c; font_rom[10'd141]=8'h0c; font_rom[10'd142]=8'h3f; font_rom[10'd143]=8'h00;
		font_rom[10'd144]=8'h1e; font_rom[10'd145]=8'h33; font_rom[10'd146]=8'h30; font_rom[10'd147]=8'h1c; font_rom[10'd148]=8'h06; font_rom[10'd149]=8'h33; font_rom[10'd150]=8'h3f; font_rom[10'd151]=8'h00;
		font_rom[10'd152]=8'h1e; font_rom[10'd153]=8'h33; font_rom[10'd154]=8'h30; font_rom[10'd155]=8'h1c; font_rom[10'd156]=8'h30; font_rom[10'd157]=8'h33; font_rom[10'd158]=8'h1e; font_rom[10'd159]=8'h00;
		font_rom[10'd160]=8'h38; font_rom[10'd161]=8'h3c; font_rom[10'd162]=8'h36; font_rom[10'd163]=8'h33; font_rom[10'd164]=8'h7f; font_rom[10'd165]=8'h30; font_rom[10'd166]=8'h78; font_rom[10'd167]=8'h00;
		font_rom[10'd168]=8'h3f; font_rom[10'd169]=8'h03; font_rom[10'd170]=8'h1f; font_rom[10'd171]=8'h30; font_rom[10'd172]=8'h30; font_rom[10'd173]=8'h33; font_rom[10'd174]=8'h1e; font_rom[10'd175]=8'h00;
		font_rom[10'd176]=8'h1c; font_rom[10'd177]=8'h06; font_rom[10'd178]=8'h03; font_rom[10'd179]=8'h1f; font_rom[10'd180]=8'h33; font_rom[10'd181]=8'h33; font_rom[10'd182]=8'h1e; font_rom[10'd183]=8'h00;
		font_rom[10'd184]=8'h3f; font_rom[10'd185]=8'h33; font_rom[10'd186]=8'h30; font_rom[10'd187]=8'h18; font_rom[10'd188]=8'h0c; font_rom[10'd189]=8'h0c; font_rom[10'd190]=8'h0c; font_rom[10'd191]=8'h00;
		font_rom[10'd192]=8'h1e; font_rom[10'd193]=8'h33; font_rom[10'd194]=8'h33; font_rom[10'd195]=8'h1e; font_rom[10'd196]=8'h33; font_rom[10'd197]=8'h33; font_rom[10'd198]=8'h1e; font_rom[10'd199]=8'h00;
		font_rom[10'd200]=8'h1e; font_rom[10'd201]=8'h33; font_rom[10'd202]=8'h33; font_rom[10'd203]=8'h3e; font_rom[10'd204]=8'h30; font_rom[10'd205]=8'h18; font_rom[10'd206]=8'h0e; font_rom[10'd207]=8'h00;
		font_rom[10'd208]=8'h00; font_rom[10'd209]=8'h0c; font_rom[10'd210]=8'h0c; font_rom[10'd211]=8'h00; font_rom[10'd212]=8'h00; font_rom[10'd213]=8'h0c; font_rom[10'd214]=8'h0c; font_rom[10'd215]=8'h00;
		font_rom[10'd216]=8'h00; font_rom[10'd217]=8'h0c; font_rom[10'd218]=8'h0c; font_rom[10'd219]=8'h00; font_rom[10'd220]=8'h00; font_rom[10'd221]=8'h0c; font_rom[10'd222]=8'h0c; font_rom[10'd223]=8'h06;
		font_rom[10'd224]=8'h18; font_rom[10'd225]=8'h0c; font_rom[10'd226]=8'h06; font_rom[10'd227]=8'h03; font_rom[10'd228]=8'h06; font_rom[10'd229]=8'h0c; font_rom[10'd230]=8'h18; font_rom[10'd231]=8'h00;
		font_rom[10'd232]=8'h00; font_rom[10'd233]=8'h00; font_rom[10'd234]=8'h3f; font_rom[10'd235]=8'h00; font_rom[10'd236]=8'h00; font_rom[10'd237]=8'h3f; font_rom[10'd238]=8'h00; font_rom[10'd239]=8'h00;
		font_rom[10'd240]=8'h06; font_rom[10'd241]=8'h0c; font_rom[10'd242]=8'h18; font_rom[10'd243]=8'h30; font_rom[10'd244]=8'h18; font_rom[10'd245]=8'h0c; font_rom[10'd246]=8'h06; font_rom[10'd247]=8'h00;
		font_rom[10'd248]=8'h1e; font_rom[10'd249]=8'h33; font_rom[10'd250]=8'h30; font_rom[10'd251]=8'h18; font_rom[10'd252]=8'h0c; font_rom[10'd253]=8'h00; font_rom[10'd254]=8'h0c; font_rom[10'd255]=8'h00;
		font_rom[10'd256]=8'h3e; font_rom[10'd257]=8'h63; font_rom[10'd258]=8'h7b; font_rom[10'd259]=8'h7b; font_rom[10'd260]=8'h7b; font_rom[10'd261]=8'h03; font_rom[10'd262]=8'h1e; font_rom[10'd263]=8'h00;
		font_rom[10'd264]=8'h0c; font_rom[10'd265]=8'h1e; font_rom[10'd266]=8'h33; font_rom[10'd267]=8'h33; font_rom[10'd268]=8'h3f; font_rom[10'd269]=8'h33; font_rom[10'd270]=8'h33; font_rom[10'd271]=8'h00;
		font_rom[10'd272]=8'h3f; font_rom[10'd273]=8'h66; font_rom[10'd274]=8'h66; font_rom[10'd275]=8'h3e; font_rom[10'd276]=8'h66; font_rom[10'd277]=8'h66; font_rom[10'd278]=8'h3f; font_rom[10'd279]=8'h00;
		font_rom[10'd280]=8'h3c; font_rom[10'd281]=8'h66; font_rom[10'd282]=8'h03; font_rom[10'd283]=8'h03; font_rom[10'd284]=8'h03; font_rom[10'd285]=8'h66; font_rom[10'd286]=8'h3c; font_rom[10'd287]=8'h00;
		font_rom[10'd288]=8'h1f; font_rom[10'd289]=8'h36; font_rom[10'd290]=8'h66; font_rom[10'd291]=8'h66; font_rom[10'd292]=8'h66; font_rom[10'd293]=8'h36; font_rom[10'd294]=8'h1f; font_rom[10'd295]=8'h00;
		font_rom[10'd296]=8'h7f; font_rom[10'd297]=8'h46; font_rom[10'd298]=8'h16; font_rom[10'd299]=8'h1e; font_rom[10'd300]=8'h16; font_rom[10'd301]=8'h46; font_rom[10'd302]=8'h7f; font_rom[10'd303]=8'h00;
		font_rom[10'd304]=8'h7f; font_rom[10'd305]=8'h46; font_rom[10'd306]=8'h16; font_rom[10'd307]=8'h1e; font_rom[10'd308]=8'h16; font_rom[10'd309]=8'h06; font_rom[10'd310]=8'h0f; font_rom[10'd311]=8'h00;
		font_rom[10'd312]=8'h3c; font_rom[10'd313]=8'h66; font_rom[10'd314]=8'h03; font_rom[10'd315]=8'h03; font_rom[10'd316]=8'h73; font_rom[10'd317]=8'h66; font_rom[10'd318]=8'h7c; font_rom[10'd319]=8'h00;
		font_rom[10'd320]=8'h33; font_rom[10'd321]=8'h33; font_rom[10'd322]=8'h33; font_rom[10'd323]=8'h3f; font_rom[10'd324]=8'h33; font_rom[10'd325]=8'h33; font_rom[10'd326]=8'h33; font_rom[10'd327]=8'h00;
		font_rom[10'd328]=8'h1e; font_rom[10'd329]=8'h0c; font_rom[10'd330]=8'h0c; font_rom[10'd331]=8'h0c; font_rom[10'd332]=8'h0c; font_rom[10'd333]=8'h0c; font_rom[10'd334]=8'h1e; font_rom[10'd335]=8'h00;
		font_rom[10'd336]=8'h78; font_rom[10'd337]=8'h30; font_rom[10'd338]=8'h30; font_rom[10'd339]=8'h30; font_rom[10'd340]=8'h33; font_rom[10'd341]=8'h33; font_rom[10'd342]=8'h1e; font_rom[10'd343]=8'h00;
		font_rom[10'd344]=8'h67; font_rom[10'd345]=8'h66; font_rom[10'd346]=8'h36; font_rom[10'd347]=8'h1e; font_rom[10'd348]=8'h36; font_rom[10'd349]=8'h66; font_rom[10'd350]=8'h67; font_rom[10'd351]=8'h00;
		font_rom[10'd352]=8'h0f; font_rom[10'd353]=8'h06; font_rom[10'd354]=8'h06; font_rom[10'd355]=8'h06; font_rom[10'd356]=8'h46; font_rom[10'd357]=8'h66; font_rom[10'd358]=8'h7f; font_rom[10'd359]=8'h00;
		font_rom[10'd360]=8'h63; font_rom[10'd361]=8'h77; font_rom[10'd362]=8'h7f; font_rom[10'd363]=8'h7f; font_rom[10'd364]=8'h6b; font_rom[10'd365]=8'h63; font_rom[10'd366]=8'h63; font_rom[10'd367]=8'h00;
		font_rom[10'd368]=8'h63; font_rom[10'd369]=8'h67; font_rom[10'd370]=8'h6f; font_rom[10'd371]=8'h7b; font_rom[10'd372]=8'h73; font_rom[10'd373]=8'h63; font_rom[10'd374]=8'h63; font_rom[10'd375]=8'h00;
		font_rom[10'd376]=8'h1c; font_rom[10'd377]=8'h36; font_rom[10'd378]=8'h63; font_rom[10'd379]=8'h63; font_rom[10'd380]=8'h63; font_rom[10'd381]=8'h36; font_rom[10'd382]=8'h1c; font_rom[10'd383]=8'h00;
		font_rom[10'd384]=8'h3f; font_rom[10'd385]=8'h66; font_rom[10'd386]=8'h66; font_rom[10'd387]=8'h3e; font_rom[10'd388]=8'h06; font_rom[10'd389]=8'h06; font_rom[10'd390]=8'h0f; font_rom[10'd391]=8'h00;
		font_rom[10'd392]=8'h1e; font_rom[10'd393]=8'h33; font_rom[10'd394]=8'h33; font_rom[10'd395]=8'h33; font_rom[10'd396]=8'h3b; font_rom[10'd397]=8'h1e; font_rom[10'd398]=8'h38; font_rom[10'd399]=8'h00;
		font_rom[10'd400]=8'h3f; font_rom[10'd401]=8'h66; font_rom[10'd402]=8'h66; font_rom[10'd403]=8'h3e; font_rom[10'd404]=8'h36; font_rom[10'd405]=8'h66; font_rom[10'd406]=8'h67; font_rom[10'd407]=8'h00;
		font_rom[10'd408]=8'h1e; font_rom[10'd409]=8'h33; font_rom[10'd410]=8'h07; font_rom[10'd411]=8'h0e; font_rom[10'd412]=8'h38; font_rom[10'd413]=8'h33; font_rom[10'd414]=8'h1e; font_rom[10'd415]=8'h00;
		font_rom[10'd416]=8'h3f; font_rom[10'd417]=8'h2d; font_rom[10'd418]=8'h0c; font_rom[10'd419]=8'h0c; font_rom[10'd420]=8'h0c; font_rom[10'd421]=8'h0c; font_rom[10'd422]=8'h1e; font_rom[10'd423]=8'h00;
		font_rom[10'd424]=8'h33; font_rom[10'd425]=8'h33; font_rom[10'd426]=8'h33; font_rom[10'd427]=8'h33; font_rom[10'd428]=8'h33; font_rom[10'd429]=8'h33; font_rom[10'd430]=8'h3f; font_rom[10'd431]=8'h00;
		font_rom[10'd432]=8'h33; font_rom[10'd433]=8'h33; font_rom[10'd434]=8'h33; font_rom[10'd435]=8'h33; font_rom[10'd436]=8'h33; font_rom[10'd437]=8'h1e; font_rom[10'd438]=8'h0c; font_rom[10'd439]=8'h00;
		font_rom[10'd440]=8'h63; font_rom[10'd441]=8'h63; font_rom[10'd442]=8'h63; font_rom[10'd443]=8'h6b; font_rom[10'd444]=8'h7f; font_rom[10'd445]=8'h77; font_rom[10'd446]=8'h63; font_rom[10'd447]=8'h00;
		font_rom[10'd448]=8'h63; font_rom[10'd449]=8'h63; font_rom[10'd450]=8'h36; font_rom[10'd451]=8'h1c; font_rom[10'd452]=8'h1c; font_rom[10'd453]=8'h36; font_rom[10'd454]=8'h63; font_rom[10'd455]=8'h00;
		font_rom[10'd456]=8'h33; font_rom[10'd457]=8'h33; font_rom[10'd458]=8'h33; font_rom[10'd459]=8'h1e; font_rom[10'd460]=8'h0c; font_rom[10'd461]=8'h0c; font_rom[10'd462]=8'h1e; font_rom[10'd463]=8'h00;
		font_rom[10'd464]=8'h7f; font_rom[10'd465]=8'h63; font_rom[10'd466]=8'h31; font_rom[10'd467]=8'h18; font_rom[10'd468]=8'h4c; font_rom[10'd469]=8'h66; font_rom[10'd470]=8'h7f; font_rom[10'd471]=8'h00;
		font_rom[10'd472]=8'h1e; font_rom[10'd473]=8'h06; font_rom[10'd474]=8'h06; font_rom[10'd475]=8'h06; font_rom[10'd476]=8'h06; font_rom[10'd477]=8'h06; font_rom[10'd478]=8'h1e; font_rom[10'd479]=8'h00;
		font_rom[10'd480]=8'h03; font_rom[10'd481]=8'h06; font_rom[10'd482]=8'h0c; font_rom[10'd483]=8'h18; font_rom[10'd484]=8'h30; font_rom[10'd485]=8'h60; font_rom[10'd486]=8'h40; font_rom[10'd487]=8'h00;
		font_rom[10'd488]=8'h1e; font_rom[10'd489]=8'h18; font_rom[10'd490]=8'h18; font_rom[10'd491]=8'h18; font_rom[10'd492]=8'h18; font_rom[10'd493]=8'h18; font_rom[10'd494]=8'h1e; font_rom[10'd495]=8'h00;
		font_rom[10'd496]=8'h08; font_rom[10'd497]=8'h1c; font_rom[10'd498]=8'h36; font_rom[10'd499]=8'h63; font_rom[10'd500]=8'h00; font_rom[10'd501]=8'h00; font_rom[10'd502]=8'h00; font_rom[10'd503]=8'h00;
		font_rom[10'd504]=8'h00; font_rom[10'd505]=8'h00; font_rom[10'd506]=8'h00; font_rom[10'd507]=8'h00; font_rom[10'd508]=8'h00; font_rom[10'd509]=8'h00; font_rom[10'd510]=8'h00; font_rom[10'd511]=8'hff;
		font_rom[10'd512]=8'h0c; font_rom[10'd513]=8'h0c; font_rom[10'd514]=8'h18; font_rom[10'd515]=8'h00; font_rom[10'd516]=8'h00; font_rom[10'd517]=8'h00; font_rom[10'd518]=8'h00; font_rom[10'd519]=8'h00;
		font_rom[10'd520]=8'h00; font_rom[10'd521]=8'h00; font_rom[10'd522]=8'h1e; font_rom[10'd523]=8'h30; font_rom[10'd524]=8'h3e; font_rom[10'd525]=8'h33; font_rom[10'd526]=8'h6e; font_rom[10'd527]=8'h00;
		font_rom[10'd528]=8'h07; font_rom[10'd529]=8'h06; font_rom[10'd530]=8'h06; font_rom[10'd531]=8'h3e; font_rom[10'd532]=8'h66; font_rom[10'd533]=8'h66; font_rom[10'd534]=8'h3b; font_rom[10'd535]=8'h00;
		font_rom[10'd536]=8'h00; font_rom[10'd537]=8'h00; font_rom[10'd538]=8'h1e; font_rom[10'd539]=8'h33; font_rom[10'd540]=8'h03; font_rom[10'd541]=8'h33; font_rom[10'd542]=8'h1e; font_rom[10'd543]=8'h00;
		font_rom[10'd544]=8'h38; font_rom[10'd545]=8'h30; font_rom[10'd546]=8'h30; font_rom[10'd547]=8'h3e; font_rom[10'd548]=8'h33; font_rom[10'd549]=8'h33; font_rom[10'd550]=8'h6e; font_rom[10'd551]=8'h00;
		font_rom[10'd552]=8'h00; font_rom[10'd553]=8'h00; font_rom[10'd554]=8'h1e; font_rom[10'd555]=8'h33; font_rom[10'd556]=8'h3f; font_rom[10'd557]=8'h03; font_rom[10'd558]=8'h1e; font_rom[10'd559]=8'h00;
		font_rom[10'd560]=8'h1c; font_rom[10'd561]=8'h36; font_rom[10'd562]=8'h06; font_rom[10'd563]=8'h0f; font_rom[10'd564]=8'h06; font_rom[10'd565]=8'h06; font_rom[10'd566]=8'h0f; font_rom[10'd567]=8'h00;
		font_rom[10'd568]=8'h00; font_rom[10'd569]=8'h00; font_rom[10'd570]=8'h6e; font_rom[10'd571]=8'h33; font_rom[10'd572]=8'h33; font_rom[10'd573]=8'h3e; font_rom[10'd574]=8'h30; font_rom[10'd575]=8'h1f;
		font_rom[10'd576]=8'h07; font_rom[10'd577]=8'h06; font_rom[10'd578]=8'h36; font_rom[10'd579]=8'h6e; font_rom[10'd580]=8'h66; font_rom[10'd581]=8'h66; font_rom[10'd582]=8'h67; font_rom[10'd583]=8'h00;
		font_rom[10'd584]=8'h0c; font_rom[10'd585]=8'h00; font_rom[10'd586]=8'h0e; font_rom[10'd587]=8'h0c; font_rom[10'd588]=8'h0c; font_rom[10'd589]=8'h0c; font_rom[10'd590]=8'h1e; font_rom[10'd591]=8'h00;
		font_rom[10'd592]=8'h30; font_rom[10'd593]=8'h00; font_rom[10'd594]=8'h30; font_rom[10'd595]=8'h30; font_rom[10'd596]=8'h30; font_rom[10'd597]=8'h33; font_rom[10'd598]=8'h33; font_rom[10'd599]=8'h1e;
		font_rom[10'd600]=8'h07; font_rom[10'd601]=8'h06; font_rom[10'd602]=8'h66; font_rom[10'd603]=8'h36; font_rom[10'd604]=8'h1e; font_rom[10'd605]=8'h36; font_rom[10'd606]=8'h67; font_rom[10'd607]=8'h00;
		font_rom[10'd608]=8'h0e; font_rom[10'd609]=8'h0c; font_rom[10'd610]=8'h0c; font_rom[10'd611]=8'h0c; font_rom[10'd612]=8'h0c; font_rom[10'd613]=8'h0c; font_rom[10'd614]=8'h1e; font_rom[10'd615]=8'h00;
		font_rom[10'd616]=8'h00; font_rom[10'd617]=8'h00; font_rom[10'd618]=8'h33; font_rom[10'd619]=8'h7f; font_rom[10'd620]=8'h7f; font_rom[10'd621]=8'h6b; font_rom[10'd622]=8'h63; font_rom[10'd623]=8'h00;
		font_rom[10'd624]=8'h00; font_rom[10'd625]=8'h00; font_rom[10'd626]=8'h1f; font_rom[10'd627]=8'h33; font_rom[10'd628]=8'h33; font_rom[10'd629]=8'h33; font_rom[10'd630]=8'h33; font_rom[10'd631]=8'h00;
		font_rom[10'd632]=8'h00; font_rom[10'd633]=8'h00; font_rom[10'd634]=8'h1e; font_rom[10'd635]=8'h33; font_rom[10'd636]=8'h33; font_rom[10'd637]=8'h33; font_rom[10'd638]=8'h1e; font_rom[10'd639]=8'h00;
		font_rom[10'd640]=8'h00; font_rom[10'd641]=8'h00; font_rom[10'd642]=8'h3b; font_rom[10'd643]=8'h66; font_rom[10'd644]=8'h66; font_rom[10'd645]=8'h3e; font_rom[10'd646]=8'h06; font_rom[10'd647]=8'h0f;
		font_rom[10'd648]=8'h00; font_rom[10'd649]=8'h00; font_rom[10'd650]=8'h6e; font_rom[10'd651]=8'h33; font_rom[10'd652]=8'h33; font_rom[10'd653]=8'h3e; font_rom[10'd654]=8'h30; font_rom[10'd655]=8'h78;
		font_rom[10'd656]=8'h00; font_rom[10'd657]=8'h00; font_rom[10'd658]=8'h3b; font_rom[10'd659]=8'h6e; font_rom[10'd660]=8'h66; font_rom[10'd661]=8'h06; font_rom[10'd662]=8'h0f; font_rom[10'd663]=8'h00;
		font_rom[10'd664]=8'h00; font_rom[10'd665]=8'h00; font_rom[10'd666]=8'h3e; font_rom[10'd667]=8'h03; font_rom[10'd668]=8'h1e; font_rom[10'd669]=8'h30; font_rom[10'd670]=8'h1f; font_rom[10'd671]=8'h00;
		font_rom[10'd672]=8'h08; font_rom[10'd673]=8'h0c; font_rom[10'd674]=8'h3e; font_rom[10'd675]=8'h0c; font_rom[10'd676]=8'h0c; font_rom[10'd677]=8'h2c; font_rom[10'd678]=8'h18; font_rom[10'd679]=8'h00;
		font_rom[10'd680]=8'h00; font_rom[10'd681]=8'h00; font_rom[10'd682]=8'h33; font_rom[10'd683]=8'h33; font_rom[10'd684]=8'h33; font_rom[10'd685]=8'h33; font_rom[10'd686]=8'h6e; font_rom[10'd687]=8'h00;
		font_rom[10'd688]=8'h00; font_rom[10'd689]=8'h00; font_rom[10'd690]=8'h33; font_rom[10'd691]=8'h33; font_rom[10'd692]=8'h33; font_rom[10'd693]=8'h1e; font_rom[10'd694]=8'h0c; font_rom[10'd695]=8'h00;
		font_rom[10'd696]=8'h00; font_rom[10'd697]=8'h00; font_rom[10'd698]=8'h63; font_rom[10'd699]=8'h6b; font_rom[10'd700]=8'h7f; font_rom[10'd701]=8'h7f; font_rom[10'd702]=8'h36; font_rom[10'd703]=8'h00;
		font_rom[10'd704]=8'h00; font_rom[10'd705]=8'h00; font_rom[10'd706]=8'h63; font_rom[10'd707]=8'h36; font_rom[10'd708]=8'h1c; font_rom[10'd709]=8'h36; font_rom[10'd710]=8'h63; font_rom[10'd711]=8'h00;
		font_rom[10'd712]=8'h00; font_rom[10'd713]=8'h00; font_rom[10'd714]=8'h33; font_rom[10'd715]=8'h33; font_rom[10'd716]=8'h33; font_rom[10'd717]=8'h3e; font_rom[10'd718]=8'h30; font_rom[10'd719]=8'h1f;
		font_rom[10'd720]=8'h00; font_rom[10'd721]=8'h00; font_rom[10'd722]=8'h3f; font_rom[10'd723]=8'h19; font_rom[10'd724]=8'h0c; font_rom[10'd725]=8'h26; font_rom[10'd726]=8'h3f; font_rom[10'd727]=8'h00;
		font_rom[10'd728]=8'h38; font_rom[10'd729]=8'h0c; font_rom[10'd730]=8'h0c; font_rom[10'd731]=8'h07; font_rom[10'd732]=8'h0c; font_rom[10'd733]=8'h0c; font_rom[10'd734]=8'h38; font_rom[10'd735]=8'h00;
		font_rom[10'd736]=8'h18; font_rom[10'd737]=8'h18; font_rom[10'd738]=8'h18; font_rom[10'd739]=8'h00; font_rom[10'd740]=8'h18; font_rom[10'd741]=8'h18; font_rom[10'd742]=8'h18; font_rom[10'd743]=8'h00;
		font_rom[10'd744]=8'h07; font_rom[10'd745]=8'h0c; font_rom[10'd746]=8'h0c; font_rom[10'd747]=8'h38; font_rom[10'd748]=8'h0c; font_rom[10'd749]=8'h0c; font_rom[10'd750]=8'h07; font_rom[10'd751]=8'h00;
		font_rom[10'd752]=8'h6e; font_rom[10'd753]=8'h3b; font_rom[10'd754]=8'h00; font_rom[10'd755]=8'h00; font_rom[10'd756]=8'h00; font_rom[10'd757]=8'h00; font_rom[10'd758]=8'h00; font_rom[10'd759]=8'h00;
		font_rom[10'd760]=8'h00; font_rom[10'd761]=8'h00; font_rom[10'd762]=8'h00; font_rom[10'd763]=8'h00; font_rom[10'd764]=8'h00; font_rom[10'd765]=8'h00; font_rom[10'd766]=8'h00; font_rom[10'd767]=8'h00;
	end

	// Divider-free text cell coordinate counters in clk_dp
	reg [5:0] col;
	reg [1:0] subx;
	reg [2:0] px;
	reg [3:0] row;
	reg [1:0] suby;
	reg [2:0] py;
	reg [9:0] row_base;

	always @(posedge clk_dp) begin
		if (rst_dp) begin
			col      <= 6'd0;
			subx     <= 2'd0;
			px       <= 3'd0;
			row      <= 4'd0;
			suby     <= 2'd0;
			py       <= 3'd0;
			row_base <= 10'd0;
		end else begin
			if (h_last) begin
				col  <= 6'd0;
				subx <= 2'd0;
				px   <= 3'd0;
				if (v_last || vcnt < TEXT_Y0 - 11'd1 || vcnt >= TEXT_Y1) begin
					row      <= 4'd0;
					suby     <= 2'd0;
					py       <= 3'd0;
					row_base <= 10'd0;
				end else if (vcnt == TEXT_Y0 - 11'd1) begin
					row      <= 4'd0;
					suby     <= 2'd0;
					py       <= 3'd0;
					row_base <= 10'd0;
				end else begin
					if (suby == 2'd2) begin
						suby <= 2'd0;
						if (py == 3'd7) begin
							py       <= 3'd0;
							row      <= row + 4'd1;
							row_base <= row_base + 10'd40;
						end else begin
							py <= py + 3'd1;
						end
					end else begin
						suby <= suby + 2'd1;
					end
				end
			end else begin
				if (hcnt < TEXT_X0 || hcnt >= TEXT_X1) begin
					col  <= 6'd0;
					subx <= 2'd0;
					px   <= 3'd0;
				end else begin
					if (subx == 2'd2) begin
						subx <= 2'd0;
						if (px == 3'd7) begin
							px  <= 3'd0;
							col <= col + 6'd1;
						end else begin
							px <= px + 3'd1;
						end
					end else begin
						subx <= subx + 2'd1;
					end
				end
			end
		end
	end

	wire in_box_w    = (hcnt >= BOX_X0) && (hcnt <= BOX_X1) && (vcnt >= BOX_Y0) && (vcnt <= BOX_Y1);
	wire in_border_w = in_box_w &&
	                   ((hcnt < BOX_X0 + 12'd4) || (hcnt > BOX_X1 - 12'd4) ||
	                    (vcnt < BOX_Y0 + 11'd4) || (vcnt > BOX_Y1 - 11'd4));
	wire in_text_w   = (hcnt >= TEXT_X0) && (hcnt <= TEXT_X1) && (vcnt >= TEXT_Y0) && (vcnt <= TEXT_Y1);
	wire [9:0] cell_addr = row_base + {4'd0, col};

	// Stage d0: character cell BRAM read
	reg [15:0] cell_d0;
	reg        in_box_d0, in_border_d0, in_text_d0;
	reg [2:0]  px_d0, py_d0;
	reg [3:0]  row_d0;

	always @(posedge clk_dp) begin
		cell_d0      <= osd_mem[cell_addr];
		in_box_d0    <= in_box_w;
		in_border_d0 <= in_border_w;
		in_text_d0   <= in_text_w;
		px_d0        <= px;
		py_d0        <= py;
		row_d0       <= row;
	end

	// Stage d1: font ROM read (aligns 100% with 2-cycle URAM pix0/pix1)
	wire [7:0] ch_d0 = cell_d0[7:0];
	wire [6:0] glyph_idx = (ch_d0 >= 8'd32 && ch_d0 <= 8'd127) ? (ch_d0[6:0] - 7'd32) : 7'd0;

	reg [7:0]  font_bits_d1;
	/* verilator lint_off UNUSEDSIGNAL */
	reg [7:0]  attr_d1;
	/* verilator lint_on UNUSEDSIGNAL */
	reg        in_box_d1, in_border_d1, in_text_d1;
	reg [2:0]  px_d1;
	reg [3:0]  row_d1;

	always @(posedge clk_dp) begin
		font_bits_d1 <= font_rom[{glyph_idx, py_d0}];
		attr_d1      <= cell_d0[15:8];
		in_box_d1    <= in_box_d0;
		in_border_d1 <= in_border_d0;
		in_text_d1   <= in_text_d0;
		px_d1        <= px_d0;
		row_d1       <= row_d0;
	end

	wire glyph_on = in_text_d1 && font_bits_d1[px_d1];
	wire is_hi    = in_text_d1 && hi_en && (row_d1 == hi_row);

	// Foreground color from attr[2:0]
	reg [7:0] fg_r, fg_g, fg_b;
	always @(*) begin
		case (attr_d1[2:0])
			3'd1: begin fg_r = 8'd64;  fg_g = 8'd216; fg_b = 8'd255; end // cyan
			3'd2: begin fg_r = 8'd142; fg_g = 8'd162; fg_b = 8'd190; end // dim
			3'd3: begin fg_r = 8'd76;  fg_g = 8'd220; fg_b = 8'd140; end // green
			3'd4: begin fg_r = 8'd255; fg_g = 8'd184; fg_b = 8'd64;  end // amber
			default: begin fg_r = 8'd244; fg_g = 8'd248; fg_b = 8'd255; end // white
		endcase
	end

	// Backdrop color with alpha dim
	reg [7:0] bg_r, bg_g, bg_b;
	always @(*) begin
		if (is_hi) begin
			bg_r = {2'b00, in_r[7:2]} + 8'd18;
			bg_g = {2'b00, in_g[7:2]} + 8'd56;
			bg_b = {2'b00, in_b[7:2]} + 8'd92;
		end else begin
			case (alpha_mod)
				2'd1: begin
					bg_r = {1'b0, in_r[7:1]} + 8'd4;
					bg_g = {1'b0, in_g[7:1]} + 8'd8;
					bg_b = {1'b0, in_b[7:1]} + 8'd14;
				end
				2'd2: begin
					bg_r = 8'd14;
					bg_g = 8'd22;
					bg_b = 8'd36;
				end
				2'd3: begin
					bg_r = in_r;
					bg_g = in_g;
					bg_b = in_b;
				end
				default: begin
					bg_r = {2'b00, in_r[7:2]} + 8'd8;
					bg_g = {2'b00, in_g[7:2]} + 8'd14;
					bg_b = {2'b00, in_b[7:2]} + 8'd24;
				end
			endcase
		end
	end

	assign out_r = (!osd_en || !in_box_d1) ? in_r : (in_border_d1 ? 8'd64  : (glyph_on ? fg_r : bg_r));
	assign out_g = (!osd_en || !in_box_d1) ? in_g : (in_border_d1 ? 8'd216 : (glyph_on ? fg_g : bg_g));
	assign out_b = (!osd_en || !in_box_d1) ? in_b : (in_border_d1 ? 8'd255 : (glyph_on ? fg_b : bg_b));
endmodule
